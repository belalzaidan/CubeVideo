#pragma once
#include "egl_context.h"
#include "layout.h"
#include "xr_math.h"

struct AImage;
class VideoDecoder;

// All GL work: binds decoded frames as an external texture (zero copy) and draws
// either the six faces of a cube-map swapchain or the two multiview eye buffers.
class Renderer {
public:
    bool init(const EglContext& egl, const Layout& layout);
    void destroy();

    // Binds the newest decoded frame, if any. Returns true if the video advanced.
    bool latchVideo(VideoDecoder& decoder);
    bool hasVideo() const { return image_ != nullptr; }

    // Cube-layer path: unpack the atlas into a GL cube map (eye: 0 left/mono, 1 right).
    void renderCube(GLuint cubeTexture, int faceSize, int eye, bool srgbTarget);
    // Eye-buffer path: draw a cube around each eye into a 2-layer texture array.
    void renderEyes(GLuint arrayTexture, int width, int height, const Mat4 viewProj[2], bool srgbTarget);

private:
    struct Common {
        GLint video, grid, cell, orient, inset, eac, linearize, contentRot;
    };
    void lookupCommon(GLuint prog, Common& u);
    void setCommon(const Common& u, bool srgbTarget);
    void releaseImage();

    const EglContext* egl_ = nullptr;
    Layout layout_;
    float contentRot_[9]{};

    GLuint videoTex_ = 0;
    AImage* image_ = nullptr;   // the frame currently bound to videoTex_
    void* eglImage_ = nullptr;
    float rect_[2][4]{};        // per-eye sub-rectangle of the video texture (offset, scale)
    float inset_ = 0.f;

    GLuint fbo_ = 0;
    GLuint emptyVao_ = 0;
    GLuint cubeVao_ = 0, cubeVbo_ = 0, cubeIbo_ = 0;

    GLuint faceProg_ = 0;
    Common faceU_{};
    GLint faceIndexLoc_ = -1, faceSizeLoc_ = -1, faceDirScaleLoc_ = -1, faceRectLoc_ = -1;

    GLuint eyeProg_ = 0;
    Common eyeU_{};
    GLint eyeViewProjLoc_ = -1, eyeRectLoc_ = -1;
};
