#include "rtp_h264_receiver.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <netinet/in.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <utility>

namespace {
constexpr size_t kMaxAccessUnitBytes = 8 * 1024 * 1024;
constexpr int kMaxVideoDimension = 8192;

bool parseInt(const std::string& text, int& value) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

std::vector<uint8_t> decodeBase64(const std::string& text) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> result;
    uint32_t accumulator = 0;
    int bits = 0;
    for (unsigned char ch : text) {
        if (ch == '=') break;
        const char* found = std::strchr(alphabet, ch);
        if (!found) return {};
        accumulator = (accumulator << 6) | static_cast<uint32_t>(found - alphabet);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<uint8_t>((accumulator >> bits) & 0xff));
        }
    }
    return result;
}

class BitReader {
public:
    explicit BitReader(const std::vector<uint8_t>& bytes) : bytes_(bytes) {}

    bool readBit(uint32_t& value) {
        if (bit_ >= bytes_.size() * 8) return false;
        value = (bytes_[bit_ / 8] >> (7 - (bit_ % 8))) & 1;
        ++bit_;
        return true;
    }

    bool readBits(unsigned count, uint32_t& value) {
        value = 0;
        for (unsigned i = 0; i < count; ++i) {
            uint32_t bit = 0;
            if (!readBit(bit)) return false;
            value = (value << 1) | bit;
        }
        return true;
    }

    bool readUe(uint32_t& value) {
        unsigned leadingZeroes = 0;
        uint32_t bit = 0;
        while (true) {
            if (!readBit(bit)) return false;
            if (bit) break;
            if (++leadingZeroes > 31) return false;
        }
        uint32_t suffix = 0;
        if (!readBits(leadingZeroes, suffix)) return false;
        value = ((1u << leadingZeroes) - 1) + suffix;
        return true;
    }

    bool readSe(int32_t& value) {
        uint32_t code = 0;
        if (!readUe(code)) return false;
        value = (code & 1) ? static_cast<int32_t>((code + 1) / 2)
                           : -static_cast<int32_t>(code / 2);
        return true;
    }

private:
    const std::vector<uint8_t>& bytes_;
    size_t bit_ = 0;
};

bool skipScalingList(BitReader& bits, unsigned count) {
    int lastScale = 8;
    int nextScale = 8;
    for (unsigned i = 0; i < count; ++i) {
        if (nextScale != 0) {
            int32_t deltaScale = 0;
            if (!bits.readSe(deltaScale)) return false;
            nextScale = (lastScale + deltaScale + 256) % 256;
        }
        lastScale = nextScale == 0 ? lastScale : nextScale;
    }
    return true;
}

bool dimensionsFromSps(const std::vector<uint8_t>& nal, int& width, int& height) {
    if (nal.size() < 4 || (nal[0] & 0x1f) != 7) return false;
    std::vector<uint8_t> rbsp;
    rbsp.reserve(nal.size());
    unsigned zeros = 0;
    for (size_t i = 1; i < nal.size(); ++i) {
        const uint8_t byte = nal[i];
        if (zeros >= 2 && byte == 3) {
            zeros = 0;
            continue;
        }
        rbsp.push_back(byte);
        zeros = byte == 0 ? zeros + 1 : 0;
    }
    BitReader bits(rbsp);
    uint32_t profile = 0, ignored = 0, chromaFormat = 1;
    if (!bits.readBits(8, profile) || !bits.readBits(8, ignored) ||
        !bits.readBits(8, ignored) || !bits.readUe(ignored)) return false;

    switch (profile) {
        case 100: case 110: case 122: case 244: case 44: case 83: case 86:
        case 118: case 128: case 138: case 139: case 134: case 135: {
            if (!bits.readUe(chromaFormat) || chromaFormat > 3) return false;
            uint32_t separateColourPlane = 0;
            if (chromaFormat == 3 && !bits.readBits(1, separateColourPlane)) return false;
            if (!bits.readUe(ignored) || !bits.readUe(ignored) ||
                !bits.readBits(1, ignored) || !bits.readBits(1, ignored)) return false;
            if (ignored) {
                const unsigned listCount = chromaFormat == 3 ? 12 : 8;
                for (unsigned i = 0; i < listCount; ++i) {
                    uint32_t present = 0;
                    if (!bits.readBits(1, present)) return false;
                    if (present && !skipScalingList(bits, i < 6 ? 16 : 64)) return false;
                }
            }
            if (separateColourPlane) chromaFormat = 0;
            break;
        }
        default:
            break;
    }

    uint32_t picOrderCountType = 0;
    if (!bits.readUe(ignored) || !bits.readUe(picOrderCountType)) return false;
    if (picOrderCountType == 0) {
        if (!bits.readUe(ignored)) return false;
    } else if (picOrderCountType == 1) {
        int32_t signedValue = 0;
        uint32_t cycle = 0;
        if (!bits.readBits(1, ignored) || !bits.readSe(signedValue) ||
            !bits.readSe(signedValue) || !bits.readUe(cycle) || cycle > 256) return false;
        for (uint32_t i = 0; i < cycle; ++i)
            if (!bits.readSe(signedValue)) return false;
    } else if (picOrderCountType > 2) {
        return false;
    }

    uint32_t frameMbsOnly = 0, widthMbsMinus1 = 0, heightMapUnitsMinus1 = 0;
    if (!bits.readUe(ignored) || !bits.readBits(1, ignored) ||
        !bits.readUe(widthMbsMinus1) || !bits.readUe(heightMapUnitsMinus1) ||
        !bits.readBits(1, frameMbsOnly)) return false;
    if (!frameMbsOnly && !bits.readBits(1, ignored)) return false;
    if (!bits.readBits(1, ignored)) return false;

    uint32_t cropFlag = 0, cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;
    if (!bits.readBits(1, cropFlag)) return false;
    if (cropFlag && (!bits.readUe(cropLeft) || !bits.readUe(cropRight) ||
                     !bits.readUe(cropTop) || !bits.readUe(cropBottom))) return false;

    const uint32_t subWidth = chromaFormat == 1 || chromaFormat == 2 ? 2 : 1;
    const uint32_t subHeight = chromaFormat == 1 ? 2 : 1;
    const uint32_t cropUnitX = chromaFormat == 0 ? 1 : subWidth;
    const uint32_t cropUnitY = chromaFormat == 0 ? (2 - frameMbsOnly)
                                                 : subHeight * (2 - frameMbsOnly);
    const uint64_t codedWidth = (static_cast<uint64_t>(widthMbsMinus1) + 1) * 16;
    const uint64_t codedHeight = (2 - frameMbsOnly) *
                                 (static_cast<uint64_t>(heightMapUnitsMinus1) + 1) * 16;
    const uint64_t cropX = (static_cast<uint64_t>(cropLeft) + cropRight) * cropUnitX;
    const uint64_t cropY = (static_cast<uint64_t>(cropTop) + cropBottom) * cropUnitY;
    if (codedWidth <= cropX || codedHeight <= cropY) return false;
    const uint64_t finalWidth = codedWidth - cropX;
    const uint64_t finalHeight = codedHeight - cropY;
    if (!finalWidth || !finalHeight || finalWidth > kMaxVideoDimension ||
        finalHeight > kMaxVideoDimension) return false;
    width = static_cast<int>(finalWidth);
    height = static_cast<int>(finalHeight);
    return true;
}

bool parseSdp(const std::string& path, int& port, int& payloadType,
              std::vector<uint8_t>& sps, std::vector<uint8_t>& pps) {
    std::ifstream file(path);
    if (!file) return false;
    bool foundVideo = false;
    bool foundRtpMap = false;
    int videoPayload = -1;
    int videoPort = -1;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("m=", 0) == 0) {
            foundVideo = false;
            foundRtpMap = false;
            std::istringstream media(line.substr(2));
            std::string kind, protocol;
            int parsedPort = 0, parsedPayload = -1;
            if (media >> kind >> parsedPort >> protocol >> parsedPayload &&
                kind == "video" && (protocol == "RTP/AVP" || protocol == "RTP/AVPF") &&
                parsedPort > 0 && parsedPort <= 65535 && parsedPayload >= 0 &&
                parsedPayload <= 127) {
                foundVideo = true;
                videoPort = parsedPort;
                videoPayload = parsedPayload;
            }
        } else if (foundVideo && line.rfind("a=rtpmap:", 0) == 0) {
            const size_t space = line.find(' ');
            if (space != std::string::npos) {
                int mappedPayload = -1;
                if (!parseInt(line.substr(9, space - 9), mappedPayload)) return false;
                if (mappedPayload == videoPayload &&
                    line.substr(space + 1).find("H264/90000") == 0) {
                    foundRtpMap = true;
                } else if (mappedPayload == videoPayload) {
                    return false;
                }
            }
        } else if (foundVideo && line.rfind("a=fmtp:", 0) == 0) {
            const size_t space = line.find(' ');
            if (space == std::string::npos) continue;
            int fmtpPayload = -1;
            if (!parseInt(line.substr(7, space - 7), fmtpPayload)) return false;
            if (fmtpPayload != videoPayload) continue;
            std::istringstream fields(line.substr(space + 1));
            std::string field;
            while (std::getline(fields, field, ';')) {
                while (!field.empty() && field.front() == ' ') field.erase(field.begin());
                if (field.rfind("sprop-parameter-sets=", 0) == 0) {
                    std::istringstream sets(field.substr(21));
                    std::string encodedSps, encodedPps;
                    if (std::getline(sets, encodedSps, ',') &&
                        std::getline(sets, encodedPps, ',')) {
                        sps = decodeBase64(encodedSps);
                        pps = decodeBase64(encodedPps);
                    }
                }
            }
        }
    }
    if (!videoPort || videoPayload < 0 || !foundRtpMap) return false;
    payloadType = videoPayload;
    port = videoPort;
    return true;
}
}  // namespace

RtpH264Receiver::~RtpH264Receiver() {
    if (socket_ >= 0) close(socket_);
}

bool RtpH264Receiver::openSdp(const std::string& path, int& width, int& height) {
    int port = 0;
    if (!parseSdp(path, port, payloadType_, sps_, pps_)) return false;

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(static_cast<uint16_t>(port));
    socket_ = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (socket_ < 0 || bind(socket_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
        return false;

    if (!sps_.empty() && !pps_.empty()) {
        if ((pps_[0] & 0x1f) != 8 || !dimensionsFromSps(sps_, width, height)) {
            sps_.clear();
            pps_.clear();
        }
    }
    return true;
}

bool RtpH264Receiver::waitForInitialKeyframe(int timeoutMs, int& width, int& height) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        std::vector<uint8_t> unit;
        int64_t ptsUs = 0;
        if (!receiveAccessUnit(unit, ptsUs, 100)) continue;
        if (accessUnitHasIdr_ && !sps_.empty() && !pps_.empty() &&
            dimensionsFromSps(sps_, width, height)) {
            initialAccessUnit_ = std::move(unit);
            initialPresentationTimeUs_ = ptsUs;
            return true;
        }
    }
    return false;
}

bool RtpH264Receiver::receivePacket(int timeoutMs) {
    timeval timeout{};
    timeout.tv_sec = timeoutMs / 1000;
    timeout.tv_usec = (timeoutMs % 1000) * 1000;
    if (setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) return false;
    uint8_t packet[65536];
    const ssize_t size = recv(socket_, packet, sizeof(packet), 0);
    if (size < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    return processRtpPacket(packet, static_cast<size_t>(size));
}

bool RtpH264Receiver::appendNal(const uint8_t* data, size_t size) {
    if (!size || accessUnit_.size() + size + 4 > kMaxAccessUnitBytes) {
        accessUnit_.clear();
        fuActive_ = false;
        return false;
    }
    accessUnit_.insert(accessUnit_.end(), {0, 0, 0, 1});
    accessUnit_.insert(accessUnit_.end(), data, data + size);
    const uint8_t type = data[0] & 0x1f;
    if (type == 7) sps_.assign(data, data + size);
    if (type == 8) pps_.assign(data, data + size);
    if (type == 5) accessUnitHasIdr_ = true;
    return true;
}

bool RtpH264Receiver::processRtpPacket(const uint8_t* data, size_t size) {
    if (size < 12 || (data[0] >> 6) != 2) return false;
    const size_t csrcCount = data[0] & 0x0f;
    size_t headerSize = 12 + csrcCount * 4;
    if (headerSize > size || (data[1] & 0x7f) != payloadType_) return false;
    if (data[0] & 0x10) {
        if (headerSize + 4 > size) return false;
        const size_t extensionSize = static_cast<size_t>((data[headerSize + 2] << 8) |
                                                          data[headerSize + 3]) * 4;
        headerSize += 4 + extensionSize;
        if (headerSize > size) return false;
    }
    size_t payloadEnd = size;
    if (data[0] & 0x20) {
        const uint8_t padding = data[size - 1];
        if (!padding || padding > payloadEnd - headerSize) return false;
        payloadEnd -= padding;
    }
    if (payloadEnd <= headerSize) return false;

    const uint16_t sequence = static_cast<uint16_t>((data[2] << 8) | data[3]);
    const uint32_t timestamp = (static_cast<uint32_t>(data[4]) << 24) |
                               (static_cast<uint32_t>(data[5]) << 16) |
                               (static_cast<uint32_t>(data[6]) << 8) | data[7];
    if (haveSequence_ && sequence != expectedSequence_) {
        accessUnit_.clear();
        fuNal_.clear();
        fuActive_ = false;
        haveTimestamp_ = false;
        discardUntilMarker_ = true;
    }
    expectedSequence_ = static_cast<uint16_t>(sequence + 1);
    haveSequence_ = true;
    if (discardUntilMarker_) {
        if (data[1] & 0x80) discardUntilMarker_ = false;
        return true;
    }

    const uint8_t* payload = data + headerSize;
    const size_t payloadSize = payloadEnd - headerSize;
    const uint8_t nalType = payload[0] & 0x1f;
    if (!haveTimestamp_ || timestamp != currentTimestamp_) {
        accessUnit_.clear();
        fuNal_.clear();
        fuActive_ = false;
        accessUnitHasIdr_ = false;
        currentTimestamp_ = timestamp;
        haveTimestamp_ = true;
    }

    if (nalType >= 1 && nalType <= 23) {
        appendNal(payload, payloadSize);
    } else if (nalType == 24) {
        size_t offset = 1;
        while (offset + 2 <= payloadSize) {
            const size_t nalSize = (static_cast<size_t>(payload[offset]) << 8) |
                                   payload[offset + 1];
            offset += 2;
            if (!nalSize || nalSize > payloadSize - offset ||
                !appendNal(payload + offset, nalSize)) return false;
            offset += nalSize;
        }
        if (offset != payloadSize) return false;
    } else if (nalType == 28 && payloadSize >= 2) {
        const uint8_t fuHeader = payload[1];
        const bool start = (fuHeader & 0x80) != 0;
        const bool end = (fuHeader & 0x40) != 0;
        if (start) {
            fuNal_.clear();
            fuNal_.push_back((payload[0] & 0xe0) | (fuHeader & 0x1f));
            fuActive_ = true;
        }
        if (!fuActive_ || fuNal_.size() + payloadSize - 2 > kMaxAccessUnitBytes) {
            fuActive_ = false;
            fuNal_.clear();
            return false;
        }
        fuNal_.insert(fuNal_.end(), payload + 2, payload + payloadSize);
        if (end) {
            appendNal(fuNal_.data(), fuNal_.size());
            fuNal_.clear();
            fuActive_ = false;
        }
    } else {
        return false;
    }

    if ((data[1] & 0x80) && !accessUnit_.empty() && !fuActive_) finishAccessUnit();
    return true;
}

void RtpH264Receiver::finishAccessUnit() {
    accessUnitReady_ = true;
}

bool RtpH264Receiver::receiveAccessUnit(std::vector<uint8_t>& data,
                                        int64_t& presentationTimeUs, int timeoutMs) {
    if (!initialAccessUnit_.empty()) {
        data = std::move(initialAccessUnit_);
        presentationTimeUs = initialPresentationTimeUs_;
        return true;
    }
    accessUnitReady_ = false;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (!receivePacket(std::max(1, static_cast<int>(remaining)))) continue;
        if (!accessUnitReady_) continue;
        data = std::move(accessUnit_);
        accessUnit_.clear();
        if (!haveFirstTimestamp_) {
            firstTimestamp_ = currentTimestamp_;
            haveFirstTimestamp_ = true;
        }
        const uint32_t ticks = currentTimestamp_ - firstTimestamp_;
        presentationTimeUs = static_cast<int64_t>(ticks) * 1000000 / 90000;
        accessUnitReady_ = false;
        return true;
    }
    return false;
}
