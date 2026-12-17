#include "egl_context.h"
#include "log.h"

#include <cstring>

namespace ext {
PFN_EGLImageTargetTexture2DOES glEGLImageTargetTexture2DOES = nullptr;
PFN_FramebufferTextureMultiviewOVR glFramebufferTextureMultiviewOVR = nullptr;
PFN_GetNativeClientBufferANDROID eglGetNativeClientBufferANDROID = nullptr;
PFN_CreateImageKHR eglCreateImageKHR = nullptr;
PFN_DestroyImageKHR eglDestroyImageKHR = nullptr;
PFN_CreateSyncKHR eglCreateSyncKHR = nullptr;
PFN_DestroySyncKHR eglDestroySyncKHR = nullptr;
PFN_DupNativeFenceFDANDROID eglDupNativeFenceFDANDROID = nullptr;
}  // namespace ext

template <typename T>
static bool load(T& fn, const char* name) {
    fn = reinterpret_cast<T>(eglGetProcAddress(name));
    if (!fn) LOGW("missing %s", name);
    return fn != nullptr;
}

static bool hasExtension(const char* list, const char* name) {
    if (!list) return false;
    const size_t len = strlen(name);
    for (const char* p = list; (p = strstr(p, name)) != nullptr; p += len) {
        const bool startOk = (p == list || p[-1] == ' ');
        const bool endOk = (p[len] == ' ' || p[len] == '\0');
        if (startOk && endOk) return true;
    }
    return false;
}

bool EglContext::init() {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (!eglInitialize(display, &major, &minor)) {
        LOGE("eglInitialize failed");
        return false;
    }

    const EGLint configAttribs[] = {
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 0, EGL_STENCIL_SIZE, 0, EGL_SAMPLES, 0,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_NONE};
    EGLint numConfigs = 0;
    if (!eglChooseConfig(display, configAttribs, &config, 1, &numConfigs) || numConfigs < 1) {
        LOGE("eglChooseConfig found no ES3 config");
        return false;
    }

    const EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttribs);
    if (context == EGL_NO_CONTEXT) {
        LOGE("eglCreateContext failed: 0x%x", eglGetError());
        return false;
    }

    const EGLint pbufferAttribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    surface = eglCreatePbufferSurface(display, config, pbufferAttribs);
    if (surface == EGL_NO_SURFACE || !eglMakeCurrent(display, surface, surface, context)) {
        LOGE("eglMakeCurrent failed: 0x%x", eglGetError());
        return false;
    }

    LOGI("EGL %d.%d, GL: %s / %s", major, minor, glGetString(GL_RENDERER), glGetString(GL_VERSION));

    const char* glExt = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    const char* eglExt = eglQueryString(display, EGL_EXTENSIONS);

    bool ok = true;
    ok &= hasExtension(glExt, "GL_OES_EGL_image_external_essl3");
    ok &= load(ext::glEGLImageTargetTexture2DOES, "glEGLImageTargetTexture2DOES");
    ok &= load(ext::eglGetNativeClientBufferANDROID, "eglGetNativeClientBufferANDROID");
    ok &= load(ext::eglCreateImageKHR, "eglCreateImageKHR");
    ok &= load(ext::eglDestroyImageKHR, "eglDestroyImageKHR");
    if (!ok) {
        LOGE("required EGLImage / external texture support is missing");
        return false;
    }

    hasMultiview = hasExtension(glExt, "GL_OVR_multiview2") &&
                   load(ext::glFramebufferTextureMultiviewOVR, "glFramebufferTextureMultiviewOVR");

    hasNativeFence = hasExtension(eglExt, "EGL_ANDROID_native_fence_sync") &&
                     load(ext::eglCreateSyncKHR, "eglCreateSyncKHR") &&
                     load(ext::eglDestroySyncKHR, "eglDestroySyncKHR") &&
                     load(ext::eglDupNativeFenceFDANDROID, "eglDupNativeFenceFDANDROID");

    LOGI("multiview: %d, native fence: %d", hasMultiview, hasNativeFence);
    return true;
}

void EglContext::destroy() {
    if (display == EGL_NO_DISPLAY) return;
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
    if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
    eglTerminate(display);
    display = EGL_NO_DISPLAY;
    surface = EGL_NO_SURFACE;
    context = EGL_NO_CONTEXT;
}
