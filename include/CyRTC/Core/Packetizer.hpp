#pragma once

/// @file Packetizer.hpp
/// Splits encoded frames into datagram-sized packets and puts them back together.
///
/// An audio frame normally fits one datagram. A video frame rarely does: FramePacketizer cuts it
/// into fragments that respect IPeerSession::maxDatagramSize(), and FrameAssembler rebuilds it on
/// the other side, tolerating reordering and duplication and giving up on frames that lost a
/// fragment.

#include <CyRTC/Core/Packet.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <vector>

namespace cyrtc {

/// What the packetizer needs to know about a frame besides its bytes.
struct FrameDescriptor {
    PacketKind kind{PacketKind::Video};
    std::uint8_t payloadType{0};
    bool keyFrame{false};
    std::uint32_t timestamp{0};
    std::uint16_t frameNumber{0};
};

/// Receives each packet of a frame, ready to be sent as one datagram. The span is valid only during
/// the call. Returning false aborts the frame (the transport refused the datagram).
using PacketSink = std::function<bool(std::span<const std::uint8_t> packet)>;

/// Cuts frames into packets. One instance per outgoing stream: it owns the sequence numbers.
///
/// Thread-safety: none.
class FramePacketizer {
public:
    /// Emits the packets of one frame through `sink`.
    ///
    /// A frame that fits is sent as a single packet with the 10-byte header. A larger one is cut
    /// into fragments of equal size (the last one may be shorter), each with the 14-byte header.
    ///
    /// @param maxDatagramSize Largest datagram the transport accepts right now.
    /// @return the number of packets emitted, or MessageTooLarge when `maxDatagramSize` leaves no
    ///         room for a payload or the frame would need more than 65535 fragments, or
    ///         TransportFailure when `sink` returned false (the packets emitted before that were
    ///         sent and the receiver will discard the incomplete frame).
    [[nodiscard]] Result<std::size_t> packetize(const FrameDescriptor &frame,
                                                std::span<const std::uint8_t> payload,
                                                std::size_t maxDatagramSize, const PacketSink &sink);

    /// Sequence number the next packet will carry.
    [[nodiscard]] std::uint16_t nextSequence() const noexcept { return sequence_; }

private:
    std::vector<std::uint8_t> scratch_;
    std::uint16_t sequence_{0};
};

struct FrameAssemblerConfig {
    /// Frames being rebuilt at the same time. When a fragment of a newer frame arrives and the
    /// table is full, the oldest incomplete frame is given up.
    std::size_t maxPendingFrames{8};

    /// A frame whose fragments stop arriving for this long is given up.
    std::chrono::milliseconds timeout{500};

    /// Upper bound of a reassembled frame, a protection against hostile fragment counts.
    std::size_t maxFrameBytes{8U * 1024U * 1024U};
};

/// A complete frame rebuilt by FrameAssembler.
struct AssembledFrame {
    PacketKind kind{PacketKind::Video};
    std::uint8_t payloadType{0};
    bool keyFrame{false};
    std::uint32_t timestamp{0};
    std::uint16_t frameNumber{0};

    /// The frame number extended past its 16-bit wrap-around: consecutive frames differ by 1.
    std::int64_t extendedFrameNumber{0};

    std::span<const std::uint8_t> payload;
};

struct FrameAssemblerStats {
    std::uint64_t framesCompleted{0};
    std::uint64_t framesDropped{0};     ///< Given up: a fragment never arrived.
    std::uint64_t duplicatePackets{0};
    std::uint64_t malformedPackets{0};  ///< Fragment fields inconsistent with the rest of the frame.
};

/// Rebuilds frames from packets. One instance per incoming stream.
///
/// Thread-safety: none.
class FrameAssembler {
public:
    explicit FrameAssembler(const FrameAssemblerConfig &config = {});

    /// Feeds one packet.
    ///
    /// @return the frame this packet completed, valid until the next call to push() or reset(), or
    ///         nullptr when the frame is still incomplete, was already delivered, or the packet was
    ///         rejected.
    [[nodiscard]] const AssembledFrame *push(const PacketView &packet, TimePoint now);

    /// Drops every frame in progress.
    void reset();

    [[nodiscard]] const FrameAssemblerStats &stats() const noexcept { return stats_; }

private:
    struct Pending {
        PacketHeader first;
        std::vector<std::vector<std::uint8_t>> fragments;
        std::vector<bool> received;
        std::size_t receivedCount{0};
        std::size_t bytes{0};
        TimePoint lastActivity{};
    };

    void expire(TimePoint now);
    [[nodiscard]] bool wasCompleted(std::int64_t frameNumber) const noexcept;
    void rememberCompleted(std::int64_t frameNumber);
    void recycle(Pending &&pending);

    FrameAssemblerConfig config_;
    std::map<std::int64_t, Pending> pending_;
    Unwrapper<std::uint16_t> frameNumbers_;
    /// Numbers of the frames delivered most recently, so that late duplicates are recognised.
    std::vector<std::int64_t> recentlyCompleted_;
    std::size_t recentCursor_{0};
    std::vector<std::vector<std::uint8_t>> fragmentPool_;
    std::vector<std::uint8_t> completedBytes_;
    AssembledFrame completed_;
    FrameAssemblerStats stats_;
};

} // namespace cyrtc
