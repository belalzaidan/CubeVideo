#pragma once
#include <atomic>
#include <string>
#include <thread>

struct AMediaExtractor;
struct AMediaCodec;
struct AImageReader;

// Hardware video decode straight into GPU-sampleable buffers:
//   AMediaExtractor -> AMediaCodec -> (Surface of) AImageReader
// A background thread feeds the decoder and releases frames on their timestamps;
// the render thread picks up the newest frame with AImageReader_acquireLatestImage.
// Video only (audio is ignored); loops at end of file.
class VideoDecoder {
public:
    ~VideoDecoder();
    bool open(const std::string& path);
    void start();
    void stop();

    AImageReader* reader() const { return reader_; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    void run();

    int fd_ = -1;
    AMediaExtractor* extractor_ = nullptr;
    AMediaCodec* codec_ = nullptr;
    AImageReader* reader_ = nullptr;
    int width_ = 0, height_ = 0;
    std::thread thread_;
    std::atomic<bool> running_{false};
    bool codecStarted_ = false;
};
