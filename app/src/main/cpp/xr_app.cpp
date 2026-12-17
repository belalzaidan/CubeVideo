#include "xr_app.h"
#include "egl_context.h"
#include "log.h"
#include "renderer.h"
#include "xr_math.h"

#include <android_native_app_glue.h>
#include <algorithm>
#include <cstring>
#include <string>

#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8 0x8C43
#endif

static constexpr XrViewConfigurationType kViewConfig = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

bool XrApp::init(android_app* app, const EglContext& egl) {
    hasMultiview_ = egl.hasMultiview;

    // 1. Android loader bootstrap.
    PFN_xrInitializeLoaderKHR initializeLoader = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&initializeLoader)));
    XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    loaderInfo.applicationVM = app->activity->vm;
    loaderInfo.applicationContext = app->activity->clazz;
    XR_CHECK(initializeLoader(reinterpret_cast<XrLoaderInitInfoBaseHeaderKHR*>(&loaderInfo)));

    // 2. Instance, with the cube-layer extension if the runtime has it.
    uint32_t extCount = 0;
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr));
    std::vector<XrExtensionProperties> exts(extCount, {XR_TYPE_EXTENSION_PROPERTIES});
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, extCount, &extCount, exts.data()));
    for (const auto& e : exts)
        if (strcmp(e.extensionName, XR_KHR_COMPOSITION_LAYER_CUBE_EXTENSION_NAME) == 0) hasCubeExt_ = true;

    std::vector<const char*> enabled = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                        XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
    if (hasCubeExt_) enabled.push_back(XR_KHR_COMPOSITION_LAYER_CUBE_EXTENSION_NAME);
    LOGI("XR_KHR_composition_layer_cube: %s", hasCubeExt_ ? "yes" : "no");

    XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidInfo.applicationVM = app->activity->vm;
    androidInfo.applicationActivity = app->activity->clazz;

    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &androidInfo;
    strncpy(ci.applicationInfo.applicationName, "CubeVideo", XR_MAX_APPLICATION_NAME_SIZE - 1);
    ci.applicationInfo.applicationVersion = 1;
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
    ci.enabledExtensionNames = enabled.data();
    XR_CHECK(xrCreateInstance(&ci, &instance_));

    // 3. System (the headset).
    XrSystemGetInfo sysInfo{XR_TYPE_SYSTEM_GET_INFO};
    sysInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XR_CHECK(xrGetSystem(instance_, &sysInfo, &systemId_));

    uint32_t viewCount = 0;
    XR_CHECK(xrEnumerateViewConfigurationViews(instance_, systemId_, kViewConfig, 0, &viewCount, nullptr));
    if (viewCount != 2) {
        LOGE("expected 2 views, got %u", viewCount);
        return false;
    }
    viewConfig_[0] = viewConfig_[1] = {XR_TYPE_VIEW_CONFIGURATION_VIEW};
    XR_CHECK(xrEnumerateViewConfigurationViews(instance_, systemId_, kViewConfig, 2, &viewCount, viewConfig_));

    // 4. The runtime must be told the GLES requirements were checked before creating a session.
    PFN_xrGetOpenGLESGraphicsRequirementsKHR getReqs = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrGetOpenGLESGraphicsRequirementsKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&getReqs)));
    XrGraphicsRequirementsOpenGLESKHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    XR_CHECK(getReqs(instance_, systemId_, &reqs));

    // 5. Session bound to our EGL context.
    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = egl.display;
    binding.config = egl.config;
    binding.context = egl.context;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = systemId_;
    XR_CHECK(xrCreateSession(instance_, &sci, &session_));

    // 6. LOCAL space: origin and forward direction are where the user was looking at start/recenter.
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rs.poseInReferenceSpace.orientation.w = 1.f;
    XR_CHECK(xrCreateReferenceSpace(session_, &rs, &space_));

    // 7. Pick a colour format: sRGB if possible (the shader then linearises the video).
    uint32_t fmtCount = 0;
    XR_CHECK(xrEnumerateSwapchainFormats(session_, 0, &fmtCount, nullptr));
    std::vector<int64_t> formats(fmtCount);
    XR_CHECK(xrEnumerateSwapchainFormats(session_, fmtCount, &fmtCount, formats.data()));
    for (int64_t want : {static_cast<int64_t>(GL_SRGB8_ALPHA8), static_cast<int64_t>(GL_RGBA8)}) {
        if (std::find(formats.begin(), formats.end(), want) != formats.end()) {
            colorFormat_ = want;
            break;
        }
    }
    if (!colorFormat_) colorFormat_ = formats.empty() ? GL_RGBA8 : formats[0];
    srgb_ = colorFormat_ == GL_SRGB8_ALPHA8;
    LOGI("swapchain format 0x%llx (sRGB=%d)", static_cast<long long>(colorFormat_), srgb_);
    return true;
}

bool XrApp::createSwapchain(int width, int height, uint32_t faceCount, uint32_t arraySize, Swapchain& out) {
    XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    sc.format = colorFormat_;
    sc.sampleCount = 1;
    sc.width = static_cast<uint32_t>(width);
    sc.height = static_cast<uint32_t>(height);
    sc.faceCount = faceCount;
    sc.arraySize = arraySize;
    sc.mipCount = 1;
    XR_CHECK(xrCreateSwapchain(session_, &sc, &out.handle));
    out.width = width;
    out.height = height;

    uint32_t n = 0;
    XR_CHECK(xrEnumerateSwapchainImages(out.handle, 0, &n, nullptr));
    out.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
    XR_CHECK(xrEnumerateSwapchainImages(out.handle, n, &n,
                                        reinterpret_cast<XrSwapchainImageBaseHeader*>(out.images.data())));
    return true;
}

bool XrApp::createSwapchains(const Layout& layout, int videoWidth, int videoHeight) {
    useCubeLayer_ = hasCubeExt_ && layout.mode != RenderMode::EyeBuffers;
    if (layout.mode == RenderMode::CubeLayer && !hasCubeExt_)
        LOGW("mode=cube requested but the runtime lacks the cube layer extension; using eye buffers");
    if (!useCubeLayer_ && !hasMultiview_) {
        LOGE("eye-buffer rendering needs GL_OVR_multiview2");
        return false;
    }

    if (useCubeLayer_) {
        int eyeW = videoWidth, eyeH = videoHeight;
        if (layout.stereo == StereoMode::LeftRight) eyeW /= 2;
        if (layout.stereo == StereoMode::TopBottom) eyeH /= 2;
        int face = layout.faceSize > 0 ? layout.faceSize
                                       : std::min(eyeW / std::max(layout.gridX, 1), eyeH / std::max(layout.gridY, 1));
        face = std::clamp(face, 64, 4096);
        cubeCount_ = layout.stereo == StereoMode::Mono ? 1 : 2;
        for (int i = 0; i < cubeCount_; ++i)
            if (!createSwapchain(face, face, 6, 1, cubeSwapchain_[i])) return false;
        LOGI("render path: compositor cube layer, %dx%d per face, %d cube(s)", face, face, cubeCount_);
    } else {
        const int w = static_cast<int>(viewConfig_[0].recommendedImageRectWidth);
        const int h = static_cast<int>(viewConfig_[0].recommendedImageRectHeight);
        if (!createSwapchain(w, h, 1, 2, eyeSwapchain_)) return false;
        LOGI("render path: multiview eye buffers, %dx%d per eye", w, h);
    }
    return true;
}

void XrApp::handleSessionState(XrSessionState state) {
    state_ = state;
    LOGI("session state -> %d", static_cast<int>(state));
    switch (state) {
        case XR_SESSION_STATE_READY: {
            XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
            bi.primaryViewConfigurationType = kViewConfig;
            if (XR_SUCCEEDED(xrBeginSession(session_, &bi))) running_ = true;
            break;
        }
        case XR_SESSION_STATE_STOPPING:
            xrEndSession(session_);
            running_ = false;
            break;
        case XR_SESSION_STATE_EXITING:
        case XR_SESSION_STATE_LOSS_PENDING:
            exitRequested_ = true;
            break;
        default:
            break;
    }
}

void XrApp::pollEvents() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
        switch (ev.type) {
            case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
                handleSessionState(reinterpret_cast<XrEventDataSessionStateChanged*>(&ev)->state);
                break;
            case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
                exitRequested_ = true;
                break;
            default:
                break;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

static bool acquireImage(const Swapchain& sc, uint32_t& index) {
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(xrAcquireSwapchainImage(sc.handle, &ai, &index))) return false;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    return XR_SUCCEEDED(xrWaitSwapchainImage(sc.handle, &wi));
}

static void releaseImage(const Swapchain& sc) {
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(sc.handle, &ri);
}

void XrApp::renderFrame(Renderer& renderer, bool newVideoFrame) {
    XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(xrWaitFrame(session_, &waitInfo, &frameState))) return;
    XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(xrBeginFrame(session_, &beginInfo))) return;

    if (newVideoFrame) cubeNeedsUpdate_ = true;

    std::vector<XrCompositionLayerBaseHeader*> layers;
    XrCompositionLayerCubeKHR cubeLayers[2];
    XrCompositionLayerProjectionView projViews[2];
    XrCompositionLayerProjection projLayer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};

    const bool canDraw = frameState.shouldRender && renderer.hasVideo();

    if (useCubeLayer_ && cubeCount_ > 0) {
        // Re-render the cube only when the video advanced: at 30/60 fps video that's
        // a fraction of display frames. Otherwise the compositor reuses the last image.
        if (canDraw && cubeNeedsUpdate_) {
            for (int i = 0; i < cubeCount_; ++i) {
                uint32_t idx = 0;
                if (!acquireImage(cubeSwapchain_[i], idx)) continue;
                renderer.renderCube(cubeSwapchain_[i].images[idx].image, cubeSwapchain_[i].width, i, srgb_);
                releaseImage(cubeSwapchain_[i]);
            }
            cubeHasImage_ = true;
            cubeNeedsUpdate_ = false;
        }
        if (cubeHasImage_ && frameState.shouldRender) {
            for (int i = 0; i < cubeCount_; ++i) {
                XrCompositionLayerCubeKHR& c = cubeLayers[i];
                c = {XR_TYPE_COMPOSITION_LAYER_CUBE_KHR};
                c.space = space_;
                c.eyeVisibility = cubeCount_ == 1 ? XR_EYE_VISIBILITY_BOTH
                                                  : (i == 0 ? XR_EYE_VISIBILITY_LEFT : XR_EYE_VISIBILITY_RIGHT);
                c.swapchain = cubeSwapchain_[i].handle;
                c.imageArrayIndex = 0;
                c.orientation = {0.f, 0.f, 0.f, 1.f};
                layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&c));
            }
        }
    } else if (!useCubeLayer_ && eyeSwapchain_.handle != XR_NULL_HANDLE && canDraw) {
        XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
        li.viewConfigurationType = kViewConfig;
        li.displayTime = frameState.predictedDisplayTime;
        li.space = space_;
        XrViewState viewState{XR_TYPE_VIEW_STATE};
        XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        uint32_t viewCount = 0;
        if (XR_SUCCEEDED(xrLocateViews(session_, &li, &viewState, 2, &viewCount, views)) &&
            (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
            Mat4 viewProj[2];
            for (int i = 0; i < 2; ++i)
                viewProj[i] = mul(projectionFromFov(views[i].fov, 0.1f, 100.f), viewFromOrientation(views[i].pose.orientation));

            uint32_t idx = 0;
            if (acquireImage(eyeSwapchain_, idx)) {
                renderer.renderEyes(eyeSwapchain_.images[idx].image, eyeSwapchain_.width, eyeSwapchain_.height,
                                    viewProj, srgb_);
                releaseImage(eyeSwapchain_);

                for (int i = 0; i < 2; ++i) {
                    projViews[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
                    projViews[i].pose = views[i].pose;
                    projViews[i].fov = views[i].fov;
                    projViews[i].subImage.swapchain = eyeSwapchain_.handle;
                    projViews[i].subImage.imageRect = {{0, 0}, {eyeSwapchain_.width, eyeSwapchain_.height}};
                    projViews[i].subImage.imageArrayIndex = static_cast<uint32_t>(i);
                }
                projLayer.space = space_;
                projLayer.viewCount = 2;
                projLayer.views = projViews;
                layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&projLayer));
            }
        }
    }

    XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
    endInfo.displayTime = frameState.predictedDisplayTime;
    endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    endInfo.layerCount = static_cast<uint32_t>(layers.size());
    endInfo.layers = layers.data();
    xrEndFrame(session_, &endInfo);
}

void XrApp::destroy() {
    for (auto& sc : cubeSwapchain_)
        if (sc.handle) xrDestroySwapchain(sc.handle);
    if (eyeSwapchain_.handle) xrDestroySwapchain(eyeSwapchain_.handle);
    if (space_) xrDestroySpace(space_);
    if (session_) xrDestroySession(session_);
    if (instance_) xrDestroyInstance(instance_);
    space_ = XR_NULL_HANDLE;
    session_ = XR_NULL_HANDLE;
    instance_ = XR_NULL_HANDLE;
}
