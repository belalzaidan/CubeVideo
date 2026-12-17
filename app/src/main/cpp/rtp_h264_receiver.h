#pragma once

#include <cstdint>
#include <string>
#include <vector>

class RtpH264Receiver {
public:
    ~RtpH264Receiver();

    bool openSdp(const std::string& path, int& width, int& height);
    bool waitForInitialKeyframe(int timeoutMs, int& width, int& height);
    bool receiveAccessUnit(std::vector<uint8_t>& data, int64_t& presentationTimeUs,
                           int timeoutMs);

    const std::vector<uint8_t>& sps() const { return sps_; }
    const std::vector<uint8_t>& pps() const { return pps_; }

private:
    bool receivePacket(int timeoutMs);
    bool processRtpPacket(const uint8_t* data, size_t size);
    bool appendNal(const uint8_t* data, size_t size);
    void finishAccessUnit();

    int socket_ = -1;
    int payloadType_ = -1;
    uint16_t expectedSequence_ = 0;
    bool haveSequence_ = false;
    bool discardUntilMarker_ = false;
    bool fuActive_ = false;
    uint32_t currentTimestamp_ = 0;
    bool haveTimestamp_ = false;
    std::vector<uint8_t> accessUnit_;
    std::vector<uint8_t> fuNal_;
    std::vector<uint8_t> sps_;
    std::vector<uint8_t> pps_;
    std::vector<uint8_t> initialAccessUnit_;
    int64_t initialPresentationTimeUs_ = 0;
    uint32_t firstTimestamp_ = 0;
    bool haveFirstTimestamp_ = false;
    bool accessUnitReady_ = false;
    bool accessUnitHasIdr_ = false;
};
