#pragma once

/// @file Packet.hpp
/// The wire format of the media datagrams: a light, RTP-like binary header in front of each payload.
///
/// One CyTransport datagram carries one packet. Multi-byte fields are big-endian.
///
/// @verbatim
///  0                   1                   2                   3
///  0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
/// +---+---+-+-+---+---------------+-------------------------------+
/// | V | K |Y|F| 0 | payload type  |        sequence number        |
/// +---+---+-+-+---+---------------+-------------------------------+
/// |                           timestamp                           |
/// +-------------------------------+-------------------------------+
/// |         frame number          |     fragment index (if F)     |
/// +-------------------------------+-------------------------------+
/// |    fragment count (if F)      |            payload ...
/// +-------------------------------+
/// @endverbatim
///
/// - V, 2 bits: format version, kPacketVersion.
/// - K, 2 bits: PacketKind (audio, video, feedback).
/// - Y, 1 bit: the frame is a key frame (video).
/// - F, 1 bit: the frame is split over several packets; the two fragment fields are present.
/// - payload type: the codec, as numbered by the negotiation; the feedback type for feedback.
/// - sequence number: +1 per packet of the same kind. Measures loss.
/// - timestamp: position of the frame on the sender's media timeline, in ticks of kMediaClockRate,
///   truncated to 32 bits. Audio and video share the timeline.
/// - frame number: +1 per frame of the same kind. Orders frames and reveals missing ones.
///
/// The header is 10 bytes, 14 for a fragment.

#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace cyrtc {

inline constexpr std::uint8_t kPacketVersion = 1;
inline constexpr std::size_t kPacketHeaderSize = 10;
inline constexpr std::size_t kFragmentExtensionSize = 4;
inline constexpr std::size_t kMaxPacketHeaderSize = kPacketHeaderSize + kFragmentExtensionSize;

enum class PacketKind : std::uint8_t {
    Audio = 0,
    Video = 1,
    Feedback = 2, ///< Receiver-to-sender reports. Not a media frame.
};

/// The decoded header of one packet.
struct PacketHeader {
    PacketKind kind{PacketKind::Audio};
    bool keyFrame{false};
    bool fragmented{false};
    std::uint8_t payloadType{0};
    std::uint16_t sequence{0};
    std::uint32_t timestamp{0};
    std::uint16_t frameNumber{0};
    std::uint16_t fragmentIndex{0}; ///< Meaningful when `fragmented`.
    std::uint16_t fragmentCount{1}; ///< Meaningful when `fragmented`; at least 1.

    [[nodiscard]] constexpr std::size_t size() const noexcept {
        return fragmented ? kMaxPacketHeaderSize : kPacketHeaderSize;
    }
};

/// A parsed packet. `payload` points into the datagram it was parsed from.
struct PacketView {
    PacketHeader header;
    std::span<const std::uint8_t> payload;
};

/// Writes `header` at the start of `output`.
/// @return the number of bytes written (header.size()), or 0 when `output` is too small.
[[nodiscard]] std::size_t writePacketHeader(const PacketHeader &header, std::span<std::uint8_t> output) noexcept;

/// Parses one datagram.
/// @return the packet, or MalformedPacket when the datagram is truncated, has another version, an
///         unknown kind or inconsistent fragment fields.
[[nodiscard]] Result<PacketView> parsePacket(std::span<const std::uint8_t> datagram) noexcept;

// ---------------------------------------------------------------------------------------------------
// Feedback
// ---------------------------------------------------------------------------------------------------

/// Payload types of PacketKind::Feedback.
inline constexpr std::uint8_t kFeedbackReceiverReport = 1;

/// What a receiver tells the sender about the media it gets, about once per second. Lost reports do
/// not matter: the next one replaces them.
struct ReceiverReport {
    /// Fraction of the packets of each kind lost since the previous report, in [0, 1].
    float audioLossRatio{0.0F};
    float videoLossRatio{0.0F};

    /// Interarrival jitter of the audio packets, in milliseconds.
    std::uint32_t audioJitterMs{0};

    /// Video frames given up since the previous report (incomplete or undecodable).
    std::uint32_t videoFramesDropped{0};
};

inline constexpr std::size_t kReceiverReportSize = 12;

/// Writes a whole feedback packet (header and report) into `output`.
/// @return the number of bytes written, or 0 when `output` is too small.
[[nodiscard]] std::size_t writeReceiverReport(const ReceiverReport &report, std::uint16_t sequence,
                                              std::span<std::uint8_t> output) noexcept;

/// Parses the payload of a kFeedbackReceiverReport packet.
[[nodiscard]] Result<ReceiverReport> parseReceiverReport(std::span<const std::uint8_t> payload) noexcept;

// ---------------------------------------------------------------------------------------------------
// Wrap-around
// ---------------------------------------------------------------------------------------------------

/// Extends a counter that wraps on the wire (sequence numbers, frame numbers, timestamps) into a
/// 64-bit value that does not. Each new value is placed within half the wire range of the previous
/// one, so reordered packets unwrap correctly.
///
/// The first value seen maps to itself, which keeps unwrapped values non-negative and lets two
/// unwrappers fed from the same counter agree.
template <class Wire>
class Unwrapper {
public:
    [[nodiscard]] constexpr std::int64_t unwrap(Wire value) noexcept {
        if (!started_) {
            started_ = true;
            last_ = static_cast<std::int64_t>(value);
            return last_;
        }
        constexpr std::int64_t range = std::int64_t{1} << (sizeof(Wire) * 8);
        const auto previous = static_cast<Wire>(static_cast<std::uint64_t>(last_));
        // Wire arithmetic gives the shortest signed distance from the previous value.
        std::int64_t delta = static_cast<std::int64_t>(static_cast<Wire>(value - previous));
        if (delta >= range / 2) {
            delta -= range;
        }
        last_ += delta;
        return last_;
    }

    /// The most recently unwrapped value. Meaningful once unwrap() has been called.
    [[nodiscard]] constexpr std::int64_t last() const noexcept { return last_; }

    constexpr void reset() noexcept {
        started_ = false;
        last_ = 0;
    }

private:
    std::int64_t last_{0};
    bool started_{false};
};

} // namespace cyrtc
