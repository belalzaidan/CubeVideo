#include "video_decoder.h"
#include "log.h"

#include <android/hardware_buffer.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static int64_t nowUs() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

VideoDecoder::~VideoDecoder() {
    stop();
    if (codec_) AMediaCodec_delete(codec_);
    if (extractor_) AMediaExtractor_delete(extractor_);
    if (reader_) AImageReader_delete(reader_);
    if (fd_ >= 0) close(fd_);
}

bool VideoDecoder::open(const std::string& path) {
    fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) return false;
    struct stat st {};
    fstat(fd_, &st);

    extractor_ = AMediaExtractor_new();
    if (AMediaExtractor_setDataSourceFd(extractor_, fd_, 0, st.st_size) != AMEDIA_OK) {
        LOGE("extractor could not read %s", path.c_str());
        return false;
    }

    AMediaFormat* format = nullptr;
    std::string mime;
    const size_t tracks = AMediaExtractor_getTrackCount(extractor_);
    for (size_t i = 0; i < tracks && !format; ++i) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(extractor_, i);
        const char* m = nullptr;
        if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && m && strncmp(m, "video/", 6) == 0) {
            AMediaExtractor_selectTrack(extractor_, i);
            mime = m;
            format = f;
        } else {
            AMediaFormat_delete(f);
        }
    }
    if (!format) {
        LOGE("no video track in %s", path.c_str());
        return false;
    }
    AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &width_);
    AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &height_);
    LOGI("video %s %dx%d", mime.c_str(), width_, height_);

    // PRIVATE format: the decoder writes its native YUV layout; the GPU samples it
    // through an external texture, which does the YUV->RGB conversion for free.
    if (AImageReader_newWithUsage(width_, height_, AIMAGE_FORMAT_PRIVATE,
                                  AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 4, &reader_) != AMEDIA_OK) {
        LOGE("AImageReader_newWithUsage failed");
        AMediaFormat_delete(format);
        return false;
    }
    ANativeWindow* window = nullptr;
    AImageReader_getWindow(reader_, &window);

    codec_ = AMediaCodec_createDecoderByType(mime.c_str());
    if (!codec_ || AMediaCodec_configure(codec_, format, window, nullptr, 0) != AMEDIA_OK) {
        LOGE("could not create/configure a %s decoder for %dx%d", mime.c_str(), width_, height_);
        AMediaFormat_delete(format);
        return false;
    }
    AMediaFormat_delete(format);
    codecStarted_ = AMediaCodec_start(codec_) == AMEDIA_OK;
    return codecStarted_;
}

void VideoDecoder::start() {
    if (!codecStarted_ || running_) return;
    running_ = true;
    thread_ = std::thread(&VideoDecoder::run, this);
}

void VideoDecoder::stop() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    if (codec_ && codecStarted_) {
        AMediaCodec_stop(codec_);
        codecStarted_ = false;
    }
}

void VideoDecoder::run() {
    bool inputDone = false;
    bool clockStarted = false;
    int64_t clockBaseUs = 0;  // wall time corresponding to presentation time 0

    while (running_) {
        // Feed compressed samples.
        if (!inputDone) {
            const ssize_t in = AMediaCodec_dequeueInputBuffer(codec_, 2000);
            if (in >= 0) {
                size_t capacity = 0;
                uint8_t* buf = AMediaCodec_getInputBuffer(codec_, in, &capacity);
                const ssize_t size = AMediaExtractor_readSampleData(extractor_, buf, capacity);
                if (size < 0) {
                    AMediaCodec_queueInputBuffer(codec_, in, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    inputDone = true;
                } else {
                    const int64_t pts = AMediaExtractor_getSampleTime(extractor_);
                    AMediaCodec_queueInputBuffer(codec_, in, 0, size, pts, 0);
                    AMediaExtractor_advance(extractor_);
                }
            }
        }

        // Drain decoded frames, releasing each to the ImageReader at its presentation time.
        AMediaCodecBufferInfo info;
        const ssize_t out = AMediaCodec_dequeueOutputBuffer(codec_, &info, 2000);
        if (out >= 0) {
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                AMediaCodec_releaseOutputBuffer(codec_, out, false);
                // Loop: rewind and restart the clock.
                AMediaCodec_flush(codec_);
                AMediaExtractor_seekTo(extractor_, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
                inputDone = false;
                clockStarted = false;
                continue;
            }
            if (!clockStarted) {
                clockBaseUs = nowUs() - info.presentationTimeUs;
                clockStarted = true;
            }
            int64_t waitUs = clockBaseUs + info.presentationTimeUs - nowUs();
            while (waitUs > 0 && running_) {
                std::this_thread::sleep_for(std::chrono::microseconds(std::min<int64_t>(waitUs, 10000)));
                waitUs = clockBaseUs + info.presentationTimeUs - nowUs();
            }
            // Drop frames that are more than 50 ms late rather than falling further behind.
            AMediaCodec_releaseOutputBuffer(codec_, out, waitUs > -50000);
        } else if (out == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* f = AMediaCodec_getOutputFormat(codec_);
            LOGI("decoder output format: %s", AMediaFormat_toString(f));
            AMediaFormat_delete(f);
        }
    }
}
