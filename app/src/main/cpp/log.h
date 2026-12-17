#pragma once
#include <android/log.h>

#define LOG_TAG "CubeVideo"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// For functions returning bool: log and bail out on an OpenXR error.
#define XR_CHECK(call)                                                              \
    do {                                                                            \
        XrResult xr_result_ = (call);                                               \
        if (XR_FAILED(xr_result_)) {                                                \
            LOGE("%s failed: %d (%s:%d)", #call, (int)xr_result_, __FILE__, __LINE__); \
            return false;                                                           \
        }                                                                           \
    } while (0)
