#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "rtp_h264_receiver.h"

struct AMediaExtractor;
struct AMediaCodec;
struct AMediaFormat;
struct AImageReader;

// Hardware video decode straight into GPU-sampleable buffers:
//   AMediaExtractor -> AMediaCodec -> (Surface of) AImageReader
// A background thread feeds the decoder and releases frames on their timestamps;
// the render thread picks up the newest frame with AImageReader_acquireLatestImage.
// Audio is ignored; file input loops at end, while RTP input runs until stopped.
class VideoDecoder {
public:
    ~VideoDecoder();
    bool open(const std::string& path);
    bool openRtp(const std::string& sdpPath);
    void start();
    void stop();

    AImageReader* reader() const { return reader_; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    void run();
    void runRtp();
    bool configureCodec(AMediaFormat* format, const std::string& mime);

    int fd_ = -1;
    AMediaExtractor* extractor_ = nullptr;
    AMediaCodec* codec_ = nullptr;
    AImageReader* reader_ = nullptr;
    int width_ = 0, height_ = 0;
    std::thread thread_;
    std::atomic<bool> running_{false};
    bool codecStarted_ = false;
    bool rtpMode_ = false;
    RtpH264Receiver rtpReceiver_;
};
