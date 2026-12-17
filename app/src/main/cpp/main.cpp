// Cube Video: plays a cubemap-projected video around the viewer on Meta Quest.
// NativeActivity + OpenXR + GLES 3; no engine, no Java.
#include "egl_context.h"
#include "layout.h"
#include "log.h"
#include "renderer.h"
#include "video_decoder.h"
#include "xr_app.h"

#include <android_native_app_glue.h>
#include <unistd.h>
#include <string>

static void onAppCmd(android_app*, int32_t cmd) {
    LOGI("app cmd %d", cmd);
}

void android_main(android_app* app) {
    JNIEnv* env = nullptr;
    app->activity->vm->AttachCurrentThread(&env, nullptr);
    app->onAppCmd = onAppCmd;

    // Files live in the app's external files dir, which adb can push to without extra permissions:
    //   /sdcard/Android/data/com.example.cubevideo/files/{video.mp4,stream.sdp,cubemap.cfg}
    const std::string dir = app->activity->externalDataPath ? app->activity->externalDataPath : "/sdcard";
    const Layout layout = Layout::load(dir + "/cubemap.cfg");

    EglContext egl;
    XrApp xr;
    Renderer renderer;
    VideoDecoder decoder;

    bool ok = egl.init() && xr.init(app, egl) && renderer.init(egl, layout);
    if (ok) {
        const std::string sdpPath = dir + "/stream.sdp";
        const bool streamMode = access(sdpPath.c_str(), R_OK) == 0;
        const bool opened = streamMode ? decoder.openRtp(sdpPath)
                                       : decoder.open(dir + "/video.mp4");
        if (opened) {
            ok = xr.createSwapchains(layout, decoder.width(), decoder.height());
            if (ok) decoder.start();
        } else {
            LOGE("could not open %s - check stream.sdp or video.mp4 (see README)",
                 streamMode ? sdpPath.c_str() : (dir + "/video.mp4").c_str());
        }
    }
    if (!ok) {
        LOGE("initialisation failed, exiting");
        ANativeActivity_finish(app->activity);
    }

    bool finishing = !ok;
    while (!app->destroyRequested) {
        // Drain Android events; block briefly only while the XR session is not running.
        for (;;) {
            int events = 0;
            android_poll_source* source = nullptr;
            const int timeoutMs = (ok && xr.sessionRunning()) ? 0 : 100;
            if (ALooper_pollOnce(timeoutMs, nullptr, &events, reinterpret_cast<void**>(&source)) < 0) break;
            if (source) source->process(app, source);
            if (app->destroyRequested) break;
        }
        if (!ok || app->destroyRequested) continue;

        xr.pollEvents();
        if (xr.exitRequested() && !finishing) {
            finishing = true;
            ANativeActivity_finish(app->activity);
        }
        if (!xr.sessionRunning()) continue;

        const bool newFrame = renderer.latchVideo(decoder);
        xr.renderFrame(renderer, newFrame);
    }

    decoder.stop();
    renderer.destroy();
    xr.destroy();
    egl.destroy();
    app->activity->vm->DetachCurrentThread();
}
