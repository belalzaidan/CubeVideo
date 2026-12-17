#pragma once
#include <EGL/egl.h>
#include <GLES3/gl3.h>

struct AHardwareBuffer;

#ifndef GL_TEXTURE_EXTERNAL_OES
#define GL_TEXTURE_EXTERNAL_OES 0x8D65
#endif
#ifndef EGL_OPENGL_ES3_BIT_KHR
#define EGL_OPENGL_ES3_BIT_KHR 0x00000040
#endif
#ifndef EGL_NATIVE_BUFFER_ANDROID
#define EGL_NATIVE_BUFFER_ANDROID 0x3140
#endif
#ifndef EGL_IMAGE_PRESERVED_KHR
#define EGL_IMAGE_PRESERVED_KHR 0x30D2
#endif
#ifndef EGL_SYNC_NATIVE_FENCE_ANDROID
#define EGL_SYNC_NATIVE_FENCE_ANDROID 0x3144
#endif

// Extension entry points, loaded once by EglContext::init().
namespace ext {
using PFN_EGLImageTargetTexture2DOES = void (*)(GLenum target, void* image);
using PFN_FramebufferTextureMultiviewOVR = void (*)(GLenum target, GLenum attachment, GLuint texture,
                                                    GLint level, GLint baseViewIndex, GLsizei numViews);
using PFN_GetNativeClientBufferANDROID = EGLClientBuffer (*)(const AHardwareBuffer* buffer);
using PFN_CreateImageKHR = void* (*)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint*);
using PFN_DestroyImageKHR = EGLBoolean (*)(EGLDisplay, void*);
using PFN_CreateSyncKHR = void* (*)(EGLDisplay, EGLenum, const EGLint*);
using PFN_DestroySyncKHR = EGLBoolean (*)(EGLDisplay, void*);
using PFN_DupNativeFenceFDANDROID = EGLint (*)(EGLDisplay, void*);

extern PFN_EGLImageTargetTexture2DOES glEGLImageTargetTexture2DOES;
extern PFN_FramebufferTextureMultiviewOVR glFramebufferTextureMultiviewOVR;
extern PFN_GetNativeClientBufferANDROID eglGetNativeClientBufferANDROID;
extern PFN_CreateImageKHR eglCreateImageKHR;
extern PFN_DestroyImageKHR eglDestroyImageKHR;
extern PFN_CreateSyncKHR eglCreateSyncKHR;
extern PFN_DestroySyncKHR eglDestroySyncKHR;
extern PFN_DupNativeFenceFDANDROID eglDupNativeFenceFDANDROID;  // may be null
}  // namespace ext

// A headless GLES 3 context (a 16x16 pbuffer): OpenXR owns everything that is displayed.
struct EglContext {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    bool hasMultiview = false;
    bool hasNativeFence = false;

    bool init();
    void destroy();
};
