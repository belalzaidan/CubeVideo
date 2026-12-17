#include "renderer.h"
#include "log.h"
#include "video_decoder.h"

#include <android/hardware_buffer.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>

#include <algorithm>
#include <cmath>
#include <string>

// ---------------------------------------------------------------------------
// Shaders
// ---------------------------------------------------------------------------

// Shared lookup: world direction -> cube face -> position in the video atlas.
// Face image convention (as seen from inside the cube): side faces have +Y up;
// "up" has its top edge towards the back (+Z); "down" has its top edge towards the front (-Z).
// That is the usual "unfolded cross". Per-face rotation/mirroring in cubemap.cfg adapts other layouts.
static const char* kSampleAtlas = R"(
uniform samplerExternalOES uVideo;
uniform vec2  uGrid;
uniform vec2  uCell[6];
uniform int   uOrient[6];
uniform float uInset;
uniform bool  uEac;
uniform bool  uLinearize;
uniform mat3  uContentRot;

// Face order: +X right, -X left, +Y up, -Y down, +Z back, -Z front.
const vec3 FACE_RIGHT[6] = vec3[6](vec3(0,0,1),  vec3(0,0,-1), vec3(1,0,0),  vec3(1,0,0),
                                   vec3(-1,0,0), vec3(1,0,0));
const vec3 FACE_UP[6]    = vec3[6](vec3(0,1,0),  vec3(0,1,0),  vec3(0,0,1),  vec3(0,0,-1),
                                   vec3(0,1,0),  vec3(0,1,0));

vec4 sampleAtlas(vec3 dir, vec4 rect) {
    vec3 d = uContentRot * dir;
    vec3 a = abs(d);
    int f; float ma;
    if (a.x >= a.y && a.x >= a.z) { f = d.x > 0.0 ? 0 : 1; ma = a.x; }
    else if (a.y >= a.z)          { f = d.y > 0.0 ? 2 : 3; ma = a.y; }
    else                          { f = d.z > 0.0 ? 4 : 5; ma = a.z; }

    // Position on the face, -1..1, x to the right and y downwards in image space.
    vec2 p = vec2(dot(d, FACE_RIGHT[f]), -dot(d, FACE_UP[f])) / ma;
    if (uEac) p = (4.0 / 3.14159265) * atan(p);

    int o = uOrient[f];
    if ((o & 4) != 0) p.x = -p.x;                           // stored mirrored
    for (int i = 0; i < (o & 3); ++i) p = vec2(-p.y, p.x);  // stored turned 90° clockwise

    vec2 uv = clamp(p * 0.5 + 0.5, vec2(uInset), vec2(1.0 - uInset));
    uv = (uCell[f] + uv) / uGrid;
    vec4 c = texture(uVideo, rect.xy + uv * rect.zw);

    // Video is sRGB-encoded; an sRGB render target re-encodes on write, so decode first.
    if (uLinearize) {
        vec3 lo = c.rgb / 12.92;
        vec3 hi = pow((c.rgb + 0.055) / 1.055, vec3(2.4));
        c.rgb = mix(hi, lo, vec3(lessThanEqual(c.rgb, vec3(0.04045))));
    }
    return vec4(c.rgb, 1.0);
}
)";

static const char* kFullscreenVS = R"(#version 300 es
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Writes one face of a GL cube map: each texel gets the colour of its direction.
static const std::string kFaceFS = std::string(R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
)") + kSampleAtlas + R"(
uniform int   uFace;
uniform float uFaceSize;
uniform vec3  uDirScale;
uniform vec4  uRect;
out vec4 oColor;

void main() {
    // Texel -> direction, per the GL cube map face table (s,t in -1..1).
    vec2 st = gl_FragCoord.xy / uFaceSize * 2.0 - 1.0;
    float sc = st.x, tc = st.y;
    vec3 d;
    if      (uFace == 0) d = vec3( 1.0, -tc, -sc);
    else if (uFace == 1) d = vec3(-1.0, -tc,  sc);
    else if (uFace == 2) d = vec3( sc,  1.0,  tc);
    else if (uFace == 3) d = vec3( sc, -1.0, -tc);
    else if (uFace == 4) d = vec3( sc, -tc,  1.0);
    else                 d = vec3(-sc, -tc, -1.0);
    oColor = sampleAtlas(d * uDirScale, uRect);
}
)";

static const char* kEyeVS = R"(#version 300 es
#extension GL_OVR_multiview2 : require
layout(num_views = 2) in;
uniform mat4 uViewProj[2];
uniform vec4 uRect[2];
layout(location = 0) in vec3 aPos;
out vec3 vDir;
flat out vec4 vRect;
void main() {
    vDir = aPos;
    vRect = uRect[gl_ViewID_OVR];
    vec4 p = uViewProj[gl_ViewID_OVR] * vec4(aPos, 1.0);
    gl_Position = vec4(p.xy, 0.0, p.w);   // depth irrelevant: the cube is the only thing drawn
}
)";

static const std::string kEyeFS = std::string(R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
)") + kSampleAtlas + R"(
in vec3 vDir;
flat in vec4 vRect;
out vec4 oColor;
void main() { oColor = sampleAtlas(normalize(vDir), vRect); }
)";

// ---------------------------------------------------------------------------

static GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        LOGE("shader compile error:\n%s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint linkProgram(const char* vs, const char* fs) {
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        LOGE("program link error:\n%s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

bool Renderer::init(const EglContext& egl, const Layout& layout) {
    egl_ = &egl;
    layout_ = layout;

    // Content rotation around +Y (column-major mat3).
    const float a = layout.yawDegrees * 3.14159265f / 180.f, c = std::cos(a), s = std::sin(a);
    const float rot[9] = {c, 0, -s, 0, 1, 0, s, 0, c};
    std::copy(rot, rot + 9, contentRot_);

    glGenTextures(1, &videoTex_);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, videoTex_);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &fbo_);
    glGenVertexArrays(1, &emptyVao_);

    faceProg_ = linkProgram(kFullscreenVS, kFaceFS.c_str());
    if (!faceProg_) return false;
    lookupCommon(faceProg_, faceU_);
    faceIndexLoc_ = glGetUniformLocation(faceProg_, "uFace");
    faceSizeLoc_ = glGetUniformLocation(faceProg_, "uFaceSize");
    faceDirScaleLoc_ = glGetUniformLocation(faceProg_, "uDirScale");
    faceRectLoc_ = glGetUniformLocation(faceProg_, "uRect");

    if (egl.hasMultiview) {
        eyeProg_ = linkProgram(kEyeVS, kEyeFS.c_str());
        if (!eyeProg_) return false;
        lookupCommon(eyeProg_, eyeU_);
        eyeViewProjLoc_ = glGetUniformLocation(eyeProg_, "uViewProj");
        eyeRectLoc_ = glGetUniformLocation(eyeProg_, "uRect");

        // Unit cube around the eye; seen from inside, so culling stays off.
        const float v[] = {-1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1,
                           -1, -1, 1,  1, -1, 1,  1, 1, 1,  -1, 1, 1};
        const GLushort idx[] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
        glGenVertexArrays(1, &cubeVao_);
        glBindVertexArray(cubeVao_);
        glGenBuffers(1, &cubeVbo_);
        glBindBuffer(GL_ARRAY_BUFFER, cubeVbo_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
        glGenBuffers(1, &cubeIbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cubeIbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);
        glBindVertexArray(0);
    }
    return true;
}

void Renderer::lookupCommon(GLuint p, Common& u) {
    u.video = glGetUniformLocation(p, "uVideo");
    u.grid = glGetUniformLocation(p, "uGrid");
    u.cell = glGetUniformLocation(p, "uCell");
    u.orient = glGetUniformLocation(p, "uOrient");
    u.inset = glGetUniformLocation(p, "uInset");
    u.eac = glGetUniformLocation(p, "uEac");
    u.linearize = glGetUniformLocation(p, "uLinearize");
    u.contentRot = glGetUniformLocation(p, "uContentRot");
}

void Renderer::setCommon(const Common& u, bool srgbTarget) {
    float cells[12];
    for (int f = 0; f < kFaceCount; ++f) {
        cells[f * 2] = static_cast<float>(layout_.cellX[f]);
        cells[f * 2 + 1] = static_cast<float>(layout_.cellY[f]);
    }
    glUniform1i(u.video, 0);
    glUniform2f(u.grid, static_cast<float>(layout_.gridX), static_cast<float>(layout_.gridY));
    glUniform2fv(u.cell, 6, cells);
    glUniform1iv(u.orient, 6, layout_.orient);
    glUniform1f(u.inset, inset_);
    glUniform1i(u.eac, layout_.eac ? 1 : 0);
    glUniform1i(u.linearize, srgbTarget ? 1 : 0);
    glUniformMatrix3fv(u.contentRot, 1, GL_FALSE, contentRot_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, videoTex_);
}

// Hand the previous frame back to the decoder once the GPU is done with it.
void Renderer::releaseImage() {
    if (!image_) return;
    int fenceFd = -1;
    if (egl_->hasNativeFence) {
        void* sync = ext::eglCreateSyncKHR(egl_->display, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr);
        glFlush();
        if (sync) {
            fenceFd = ext::eglDupNativeFenceFDANDROID(egl_->display, sync);
            ext::eglDestroySyncKHR(egl_->display, sync);
        }
    }
    if (fenceFd >= 0) {
        AImage_deleteAsync(image_, fenceFd);   // takes ownership of the fd
    } else {
        glFinish();
        AImage_delete(image_);
    }
    if (eglImage_) ext::eglDestroyImageKHR(egl_->display, eglImage_);
    image_ = nullptr;
    eglImage_ = nullptr;
}

bool Renderer::latchVideo(VideoDecoder& decoder) {
    AImageReader* reader = decoder.reader();
    if (!reader) return false;

    AImage* img = nullptr;
    if (AImageReader_acquireLatestImage(reader, &img) != AMEDIA_OK || !img) return false;

    AHardwareBuffer* hb = nullptr;
    if (AImage_getHardwareBuffer(img, &hb) != AMEDIA_OK || !hb) {
        AImage_delete(img);
        return false;
    }
    AHardwareBuffer_Desc desc{};
    AHardwareBuffer_describe(hb, &desc);

    const EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    void* eimg = ext::eglCreateImageKHR(egl_->display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                        ext::eglGetNativeClientBufferANDROID(hb), attrs);
    if (!eimg) {
        LOGE("eglCreateImageKHR failed: 0x%x", eglGetError());
        AImage_delete(img);
        return false;
    }

    // Swap in the new frame: the texture now refers to the new buffer, so the old one can go.
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, videoTex_);
    ext::glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES, eimg);
    releaseImage();
    image_ = img;
    eglImage_ = eimg;

    // Visible area (decoders often pad, e.g. 1088 rows for 1080) in texture coordinates.
    AImageCropRect crop{};
    if (AImage_getCropRect(img, &crop) != AMEDIA_OK || crop.right <= crop.left || crop.bottom <= crop.top)
        crop = {0, 0, static_cast<int32_t>(desc.width), static_cast<int32_t>(desc.height)};
    const float bw = static_cast<float>(desc.width), bh = static_cast<float>(desc.height);
    const float x0 = crop.left / bw, y0 = crop.top / bh;
    const float sw = (crop.right - crop.left) / bw, sh = (crop.bottom - crop.top) / bh;

    for (int eye = 0; eye < 2; ++eye) {
        float* r = rect_[eye];
        r[0] = x0; r[1] = y0; r[2] = sw; r[3] = sh;
        if (layout_.stereo == StereoMode::TopBottom) { r[3] *= 0.5f; r[1] += eye * r[3]; }
        if (layout_.stereo == StereoMode::LeftRight) { r[2] *= 0.5f; r[0] += eye * r[2]; }
        if (layout_.flipV) { r[1] += r[3]; r[3] = -r[3]; }
    }

    // Half a texel of one face, to keep bilinear filtering from bleeding across face seams.
    const float facePx = std::min(std::fabs(rect_[0][2]) * bw / layout_.gridX,
                                  std::fabs(rect_[0][3]) * bh / layout_.gridY);
    inset_ = facePx > 1.f ? 0.5f / facePx : 0.f;
    return true;
}

void Renderer::renderCube(GLuint cubeTexture, int faceSize, int eye, bool srgbTarget) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
    glViewport(0, 0, faceSize, faceSize);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);

    glUseProgram(faceProg_);
    setCommon(faceU_, srgbTarget);
    glUniform1f(faceSizeLoc_, static_cast<float>(faceSize));
    glUniform3f(faceDirScaleLoc_, 1.f, 1.f, layout_.cubeFlipZ ? -1.f : 1.f);
    glUniform4fv(faceRectLoc_, 1, rect_[eye]);
    glBindVertexArray(emptyVao_);

    const GLenum discard = GL_COLOR_ATTACHMENT0;
    for (int f = 0; f < 6; ++f) {
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, cubeTexture, 0);
        glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &discard);  // no need to load old contents
        glUniform1i(faceIndexLoc_, f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glBindVertexArray(0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
}

void Renderer::renderEyes(GLuint arrayTexture, int width, int height, const Mat4 viewProj[2], bool srgbTarget) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
    ext::glFramebufferTextureMultiviewOVR(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, arrayTexture, 0, 0, 2);
    const GLenum discard = GL_COLOR_ATTACHMENT0;
    glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &discard);
    glViewport(0, 0, width, height);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);

    glUseProgram(eyeProg_);
    setCommon(eyeU_, srgbTarget);
    glUniformMatrix4fv(eyeViewProjLoc_, 2, GL_FALSE, viewProj[0].m);
    glUniform4fv(eyeRectLoc_, 2, rect_[0]);

    glBindVertexArray(cubeVao_);
    glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, nullptr);
    glBindVertexArray(0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
}

void Renderer::destroy() {
    releaseImage();
    if (faceProg_) glDeleteProgram(faceProg_);
    if (eyeProg_) glDeleteProgram(eyeProg_);
    if (cubeVbo_) glDeleteBuffers(1, &cubeVbo_);
    if (cubeIbo_) glDeleteBuffers(1, &cubeIbo_);
    if (cubeVao_) glDeleteVertexArrays(1, &cubeVao_);
    if (emptyVao_) glDeleteVertexArrays(1, &emptyVao_);
    if (fbo_) glDeleteFramebuffers(1, &fbo_);
    if (videoTex_) glDeleteTextures(1, &videoTex_);
    faceProg_ = eyeProg_ = cubeVbo_ = cubeIbo_ = cubeVao_ = emptyVao_ = fbo_ = videoTex_ = 0;
}
