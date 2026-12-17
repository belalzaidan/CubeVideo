#include "layout.h"
#include "log.h"

#include <cctype>
#include <fstream>
#include <sstream>

// Default: ffmpeg's "c3x2" output with face order "rludfb":
//   row 0: right(+X) left(-X) up(+Y)
//   row 1: down(-Y) front(-Z) back(+Z)
Layout::Layout() {
    const int def[kFaceCount][2] = {
        {0, 0},  // +X right
        {1, 0},  // -X left
        {2, 0},  // +Y up
        {0, 1},  // -Y down
        {2, 1},  // +Z back
        {1, 1},  // -Z front
    };
    for (int f = 0; f < kFaceCount; ++f) {
        cellX[f] = def[f][0];
        cellY[f] = def[f][1];
        orient[f] = 0;
    }
}

static std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static int faceFromName(const std::string& k) {
    if (k == "right") return kPosX;
    if (k == "left") return kNegX;
    if (k == "up") return kPosY;
    if (k == "down") return kNegY;
    if (k == "back") return kPosZ;
    if (k == "front") return kNegZ;
    return -1;
}

Layout Layout::load(const std::string& path) {
    Layout L;
    std::ifstream in(path);
    if (!in) {
        LOGI("no %s, using the default 3x2 layout", path.c_str());
        return L;
    }
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        if (auto hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        std::istringstream v(trim(line.substr(eq + 1)));

        if (int f = faceFromName(key); f >= 0) {
            int col = 0, row = 0, rot = 0, mirror = 0;
            if (!(v >> col >> row)) {
                LOGW("%s:%d: expected '<column> <row> [rotation] [mirror]'", path.c_str(), lineNo);
                continue;
            }
            v >> rot >> mirror;
            L.cellX[f] = col;
            L.cellY[f] = row;
            L.orient[f] = (((rot / 90) % 4 + 4) % 4) | (mirror ? 4 : 0);
        } else if (key == "grid") {
            v >> L.gridX >> L.gridY;
        } else if (key == "eac") {
            int b = 0; v >> b; L.eac = b != 0;
        } else if (key == "stereo") {
            std::string s; v >> s;
            L.stereo = s == "tb" ? StereoMode::TopBottom : s == "lr" ? StereoMode::LeftRight : StereoMode::Mono;
        } else if (key == "yaw") {
            v >> L.yawDegrees;
        } else if (key == "flip_v") {
            int b = 0; v >> b; L.flipV = b != 0;
        } else if (key == "face_size") {
            v >> L.faceSize;
        } else if (key == "mode") {
            std::string s; v >> s;
            L.mode = s == "cube" ? RenderMode::CubeLayer : s == "eye" ? RenderMode::EyeBuffers : RenderMode::Auto;
        } else if (key == "cube_flip_z") {
            int b = 0; v >> b; L.cubeFlipZ = b != 0;
        } else {
            LOGW("%s:%d: unknown key '%s'", path.c_str(), lineNo, key.c_str());
        }
    }
    LOGI("loaded %s: grid %dx%d eac=%d stereo=%d yaw=%.1f", path.c_str(), L.gridX, L.gridY, L.eac,
         (int)L.stereo, L.yawDegrees);
    return L;
}
