#pragma once
#include "xr_platform.h"
#include "layout.h"

#include <vector>

struct android_app;
struct EglContext;
class Renderer;

struct Swapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    int32_t width = 0, height = 0;
    std::vector<XrSwapchainImageOpenGLESKHR> images;
};

// Owns the OpenXR instance/session and runs the per-frame protocol.
class XrApp {
public:
    bool init(android_app* app, const EglContext& egl);
    // Called once the video size is known. Chooses cube layer vs. eye buffers.
    bool createSwapchains(const Layout& layout, int videoWidth, int videoHeight);
    void pollEvents();
    void renderFrame(Renderer& renderer, bool newVideoFrame);
    void destroy();

    bool sessionRunning() const { return running_; }
    bool exitRequested() const { return exitRequested_; }

private:
    bool createSwapchain(int width, int height, uint32_t faceCount, uint32_t arraySize, Swapchain& out);
    void handleSessionState(XrSessionState state);

    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId systemId_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSpace space_ = XR_NULL_HANDLE;
    XrSessionState state_ = XR_SESSION_STATE_UNKNOWN;
    bool running_ = false;
    bool exitRequested_ = false;

    bool hasCubeExt_ = false;
    bool hasMultiview_ = false;
    bool useCubeLayer_ = false;
    int64_t colorFormat_ = 0;
    bool srgb_ = false;

    XrViewConfigurationView viewConfig_[2]{};
    Swapchain eyeSwapchain_;      // eye-buffer path: one 2-layer array (multiview)
    Swapchain cubeSwapchain_[2];  // cube-layer path: [1] only used for stereo
    int cubeCount_ = 0;
    bool cubeHasImage_ = false;   // a released image exists, so the layer can be submitted
    bool cubeNeedsUpdate_ = false;
};
