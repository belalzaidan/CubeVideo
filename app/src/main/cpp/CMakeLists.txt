cmake_minimum_required(VERSION 3.22.1)
project(cubevideo C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# OpenXR loader + headers, delivered by the Khronos AAR through Prefab.
find_package(OpenXR REQUIRED CONFIG)

add_library(native_app_glue STATIC
    ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
target_include_directories(native_app_glue PUBLIC
    ${ANDROID_NDK}/sources/android/native_app_glue)

add_library(cubevideo SHARED
    main.cpp
    egl_context.cpp
    layout.cpp
    video_decoder.cpp
    rtp_h264_receiver.cpp
    renderer.cpp
    xr_app.cpp)

target_compile_options(cubevideo PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Keep the NativeActivity entry point that native_app_glue exports.
target_link_options(cubevideo PRIVATE -u ANativeActivity_onCreate)

target_link_libraries(cubevideo PRIVATE
    native_app_glue
    OpenXR::openxr_loader
    android
    log
    EGL
    GLESv3
    mediandk
    nativewindow)
