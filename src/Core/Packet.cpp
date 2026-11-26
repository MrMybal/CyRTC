#include <CyRTC/Core/Packet.hpp>

#include "Core/ByteIo.hpp"

#include <algorithm>
#include <cmath>

namespace cyrtc {

namespace {

constexpr std::uint8_t kKeyFrameBit = 0x08;
constexpr std::uint8_t kFragmentedBit = 0x04;

[[nodiscard]] std::uint16_t ratioToQ16(float ratio) noexcept {
    const float clamped = std::clamp(ratio, 0.0F, 1.0F);
    return static_cast<std::uint16_t>(std::lround(clamped * 65535.0F));
}

} // namespace

std::size_t writePacketHeader(const PacketHeader &header, std::span<std::uint8_t> output) noexcept {
    const std::size_t size = header.size();
    if (output.size() < size) {
        return 0;
    }
    std::uint8_t first = static_cast<std::uint8_t>(kPacketVersion << 6);
    first = static_cast<std::uint8_t>(first | ((static_cast<unsigned>(header.kind) & 0x03U) << 4));
    if (header.keyFrame) {
        first |= kKeyFrameBit;
    }
    if (header.fragmented) {
        first |= kFragmentedBit;
    }
    std::uint8_t *out = output.data();
    out[0] = first;
    out[1] = header.payloadType;
    detail::putU16(out + 2, header.sequence);
    detail::putU32(out + 4, header.timestamp);
    detail::putU16(out + 8, header.frameNumber);
    if (header.fragmented) {
        detail::putU16(out + 10, header.fragmentIndex);
        detail::putU16(out + 12, header.fragmentCount);
    }
    return size;
}

Result<PacketView> parsePacket(std::span<const std::uint8_t> datagram) noexcept {
    if (datagram.size() < kPacketHeaderSize) {
        return RtcError::MalformedPacket;
    }
    const std::uint8_t *in = datagram.data();
    if ((in[0] >> 6) != kPacketVersion) {
        return RtcError::MalformedPacket;
    }
    const unsigned kind = (in[0] >> 4) & 0x03U;
    if (kind > static_cast<unsigned>(PacketKind::Feedback)) {
        return RtcError::MalformedPacket;
    }

    PacketView packet;
    PacketHeader &header = packet.header;
    header.kind = static_cast<PacketKind>(kind);
    header.keyFrame = (in[0] & kKeyFrameBit) != 0;
    header.fragmented = (in[0] & kFragmentedBit) != 0;
    header.payloadType = in[1];
    header.sequence = detail::getU16(in + 2);
    header.timestamp = detail::getU32(in + 4);
    header.frameNumber = detail::getU16(in + 8);
    if (header.fragmented) {
        if (datagram.size() < kMaxPacketHeaderSize) {
            return RtcError::MalformedPacket;
        }
        header.fragmentIndex = detail::getU16(in + 10);
        header.fragmentCount = detail::getU16(in + 12);
        if (header.fragmentCount == 0 || header.fragmentIndex >= header.fragmentCount) {
            return RtcError::MalformedPacket;
        }
    }
    packet.payload = datagram.subspan(header.size());
    return packet;
}

std::size_t writeReceiverReport(const ReceiverReport &report, std::uint16_t sequence,
                                std::span<std::uint8_t> output) noexcept {
    PacketHeader header;
    header.kind = PacketKind::Feedback;
    header.payloadType = kFeedbackReceiverReport;
    header.sequence = sequence;
    if (output.size() < kPacketHeaderSize + kReceiverReportSize) {
        return 0;
    }
    const std::size_t offset = writePacketHeader(header, output);
    std::uint8_t *out = output.data() + offset;
    detail::putU16(out, ratioToQ16(report.audioLossRatio));
    detail::putU16(out + 2, ratioToQ16(report.videoLossRatio));
    detail::putU32(out + 4, report.audioJitterMs);
    detail::putU32(out + 8, report.videoFramesDropped);
    return offset + kReceiverReportSize;
}

Result<ReceiverReport> parseReceiverReport(std::span<const std::uint8_t> payload) noexcept {
    if (payload.size() < kReceiverReportSize) {
        return RtcError::MalformedPacket;
    }
    const std::uint8_t *in = payload.data();
    ReceiverReport report;
    report.audioLossRatio = static_cast<float>(detail::getU16(in)) / 65535.0F;
    report.videoLossRatio = static_cast<float>(detail::getU16(in + 2)) / 65535.0F;
    report.audioJitterMs = detail::getU32(in + 4);
    report.videoFramesDropped = detail::getU32(in + 8);
    return report;
}

} // namespace cyrtc
