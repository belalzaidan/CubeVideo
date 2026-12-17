#pragma once
#include <cmath>
#include "xr_platform.h"

// Column-major 4x4 matrix, as GL expects.
struct Mat4 {
    float m[16];
};

inline Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float s = 0.f;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

// Asymmetric GL projection (clip z in -1..1) from an OpenXR field of view.
inline Mat4 projectionFromFov(const XrFovf& fov, float nearZ, float farZ) {
    const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight);
    const float u = std::tan(fov.angleUp), d = std::tan(fov.angleDown);
    const float w = r - l, h = u - d;
    Mat4 p{};
    p.m[0] = 2.f / w;
    p.m[5] = 2.f / h;
    p.m[8] = (r + l) / w;
    p.m[9] = (u + d) / h;
    p.m[10] = -(farZ + nearZ) / (farZ - nearZ);
    p.m[11] = -1.f;
    p.m[14] = -(2.f * farZ * nearZ) / (farZ - nearZ);
    return p;
}

// View matrix from a head orientation only: translation is dropped so the
// cube stays centred on the eye, i.e. the content is at infinity (3DoF).
inline Mat4 viewFromOrientation(const XrQuaternionf& q) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    // Rotation matrix R (row-major notation r[row][col]).
    const float r00 = 1 - 2 * (y * y + z * z), r01 = 2 * (x * y - z * w), r02 = 2 * (x * z + y * w);
    const float r10 = 2 * (x * y + z * w), r11 = 1 - 2 * (x * x + z * z), r12 = 2 * (y * z - x * w);
    const float r20 = 2 * (x * z - y * w), r21 = 2 * (y * z + x * w), r22 = 1 - 2 * (x * x + y * y);
    // View = R^T. Column-major storage: m[col*4+row] = R^T[row][col] = R[col][row].
    Mat4 v{};
    v.m[0] = r00; v.m[1] = r01; v.m[2] = r02;
    v.m[4] = r10; v.m[5] = r11; v.m[6] = r12;
    v.m[8] = r20; v.m[9] = r21; v.m[10] = r22;
    v.m[15] = 1.f;
    return v;
}
