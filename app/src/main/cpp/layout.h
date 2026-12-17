#pragma once
#include <string>

// Cube faces, in the order the shaders use. OpenXR axes: +X right, +Y up, -Z forward.
enum Face { kPosX = 0, kNegX, kPosY, kNegY, kPosZ, kNegZ, kFaceCount };

enum class StereoMode { Mono, TopBottom, LeftRight };
enum class RenderMode { Auto, CubeLayer, EyeBuffers };

// How the six faces are packed into each video frame, plus playback options.
// Loaded from cubemap.cfg next to the video; see tools/cubemap.cfg for the format.
struct Layout {
    int gridX = 3, gridY = 2;      // atlas size in faces
    int cellX[kFaceCount];         // atlas column of each face
    int cellY[kFaceCount];         // atlas row of each face
    int orient[kFaceCount];        // bits 0-1: clockwise 90° turns, bit 2: mirrored
    bool eac = false;              // equi-angular cubemap (YouTube style)
    StereoMode stereo = StereoMode::Mono;
    float yawDegrees = 0.f;        // spin the whole sphere around the vertical axis
    bool flipV = false;            // if the decoded frame comes out upside down
    int faceSize = 0;              // cube-layer face resolution; 0 = match the video
    RenderMode mode = RenderMode::Auto;
    bool cubeFlipZ = false;        // if the compositor's cube layer shows a mirror image

    Layout();
    static Layout load(const std::string& path);
};
