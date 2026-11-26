#pragma once

/// @file JitterBuffer.hpp
/// Adaptive jitter buffers: they turn the irregular arrival of packets into the regular playout a
/// decoder needs, and decide what to do about what is missing.
///
/// - AudioJitterBuffer is pulled once per frame period by the audio playout. It hides reordering,
///   measures the network jitter and holds just enough frames to ride it out, tells the decoder when
///   to conceal a loss, and trims its own delay when the network calms down.
/// - VideoJitterBuffer releases each encoded picture when its time comes on a playout clock, which
///   the audio pipeline drives: that is what keeps lips and voice together. It also watches the
///   decoding chain and reports when only a key frame can repair it.
///
/// Both classes are plain state machines with the clock passed in: they start no thread, and the
/// same sequence of calls always produces the same results.

#include <CyRTC/Core/MediaClock.hpp>
#include <CyRTC/Core/Types.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace cyrtc {

// ---------------------------------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------------------------------

struct AudioJitterConfig {
    /// Duration of one encoded frame.
    std::uint32_t frameDurationMs{20};

    /// Bounds of the adaptive delay, and its value before the jitter has been measured.
    std::uint32_t minDelayMs{20};
    std::uint32_t maxDelayMs{400};
    std::uint32_t initialDelayMs{40};

    /// Frames kept at most. When the buffer overflows (the playout stopped pulling), the oldest
    /// frames are discarded.
    std::size_t maxFrames{100};

    /// After this much uninterrupted concealment the stream is considered interrupted: the buffer
    /// stops asking for concealment and refills before it plays again.
    std::uint32_t maxConcealmentMs{200};
};

/// What pop() asks the caller to do for the next frame period.
enum class AudioPopStatus : std::uint8_t {
    Frame,     ///< Decode `payload`.
    Lost,      ///< The frame is missing but later ones are here: recover it from `nextPayload` when
               ///< the codec has FEC, conceal it otherwise.
    Underrun,  ///< Nothing to play yet: conceal. The missing frame may still arrive and be played.
    Buffering, ///< The stream has not started, or is refilling after an interruption: play silence.
};

struct AudioPopResult {
    AudioPopStatus status{AudioPopStatus::Buffering};

    /// Frame number and media timestamp of the period being played. For Lost and Underrun they are
    /// those the missing frame has (or would have). 0 while buffering.
    std::int64_t frameNumber{0};
    MediaTicks timestamp{0};

    /// The encoded frame, for Frame. Valid until the next call on the buffer.
    std::span<const std::uint8_t> payload;

    /// The encoded frame that follows a Lost one, empty when it is not there. Valid until the next
    /// call on the buffer.
    std::span<const std::uint8_t> nextPayload;
};

struct AudioJitterStats {
    std::uint64_t framesReceived{0};
    std::uint64_t framesPlayed{0};
    std::uint64_t framesLost{0};      ///< Never arrived in time: concealed or recovered.
    std::uint64_t framesLate{0};      ///< Arrived after their turn: dropped.
    std::uint64_t framesDuplicate{0};
    std::uint64_t framesDiscarded{0}; ///< Dropped to shrink the delay, or on overflow.
    std::uint64_t underruns{0};       ///< Frame periods concealed because the buffer was empty.

    double jitterMs{0.0};             ///< Smoothed interarrival jitter.
    std::uint32_t targetDelayMs{0};   ///< Delay the buffer currently aims for.
    std::uint32_t currentDelayMs{0};  ///< Audio currently waiting in the buffer.
};

/// Reorders, delays and accounts for the encoded frames of one incoming audio stream.
///
/// Thread-safety: none. The network side (push) and the playout side (pop) must be serialized by
/// the owner.
class AudioJitterBuffer {
public:
    explicit AudioJitterBuffer(const AudioJitterConfig &config = {});

    /// Stores one received frame.
    ///
    /// @param frameNumber Unwrapped frame number: consecutive frames differ by 1.
    /// @param timestamp   Unwrapped media timestamp of the first sample of the frame.
    /// @param arrival     When the packet was received.
    void push(std::int64_t frameNumber, MediaTicks timestamp, std::span<const std::uint8_t> payload,
              TimePoint arrival);

    /// Takes the frame for the next period. Call it once per frame duration, at the pace of the
    /// playout device: that pace is the clock of the buffer.
    [[nodiscard]] AudioPopResult pop(TimePoint now);

    /// Empties the buffer and forgets the stream position and the jitter estimate.
    void reset();

    [[nodiscard]] AudioJitterStats stats() const noexcept;

    [[nodiscard]] const AudioJitterConfig &config() const noexcept { return config_; }

private:
    struct Frame {
        MediaTicks timestamp{0};
        std::vector<std::uint8_t> payload;
    };

    [[nodiscard]] std::uint32_t bufferedMs() const noexcept;
    void updateTarget() noexcept;
    void recycle(std::vector<std::uint8_t> &&storage);

    AudioJitterConfig config_;
    MediaTicks frameTicks_{0};
    std::map<std::int64_t, Frame> frames_;
    std::vector<std::vector<std::uint8_t>> pool_;
    Frame current_;

    bool started_{false};       ///< Playout position is defined.
    bool buffering_{true};
    std::int64_t nextFrame_{0};
    MediaTicks nextTimestamp_{0};
    std::uint32_t concealedMs_{0};
    std::uint32_t excessPops_{0};

    bool haveTransit_{false};
    double lastTransitMs_{0.0};
    double jitterMs_{0.0};
    double peakJitterMs_{0.0};
    std::uint32_t targetDelayMs_{0};
    TimePoint epoch_{};

    AudioJitterStats stats_;
};

// ---------------------------------------------------------------------------------------------------
// Video
// ---------------------------------------------------------------------------------------------------

struct VideoJitterConfig {
    /// Delay between the arrival of a picture and its release when no audio drives the playout
    /// clock. It absorbs the network jitter and the spread of a large frame over several packets.
    std::uint32_t targetDelayMs{60};

    /// A picture never waits longer than this for its playout time. A playout clock that would ask
    /// for more is considered out of step and ignored.
    std::uint32_t maxDelayMs{1000};

    /// Pictures kept at most. Beyond that the chain is dropped up to the next key frame.
    std::size_t maxFrames{60};

    /// How long a picture waits for a missing predecessor that may only be reordered, before the
    /// decoding chain is declared broken.
    std::uint32_t reorderWaitMs{30};

    /// A playout clock anchored longer ago than this is no longer driven by audio.
    std::uint32_t audioSyncMaxAgeMs{500};
};

/// One complete encoded picture.
struct EncodedVideoFrame {
    std::int64_t frameNumber{0};
    MediaTicks timestamp{0};
    bool keyFrame{false};
    std::uint8_t payloadType{0};
    std::vector<std::uint8_t> payload;
    TimePoint arrival{};
};

struct VideoJitterStats {
    std::uint64_t framesReceived{0};
    std::uint64_t framesReleased{0};
    std::uint64_t framesDropped{0};       ///< Undecodable (broken chain), late duplicates, overflow.
    std::uint64_t chainBreaks{0};         ///< Times a key frame became necessary.
    std::uint32_t framesBuffered{0};
    bool waitingForKeyFrame{true};
    bool audioSynchronized{false};        ///< The last release was timed by the playout clock.
};

/// Orders, times and gates the encoded pictures of one incoming video stream.
///
/// Thread-safety: none. The network side (push) and the decoding side (pop) must be serialized by
/// the owner.
class VideoJitterBuffer {
public:
    explicit VideoJitterBuffer(const VideoJitterConfig &config = {});

    /// Stores one complete picture.
    void push(EncodedVideoFrame frame);

    /// Returns the next picture when it is decodable and due.
    ///
    /// @param playout The playout clock of the sending peer (RtcSession::playoutClock()), or nullptr.
    ///                When it is anchored by audio, pictures are released at the instant the clock
    ///                reaches their timestamp; otherwise `targetDelayMs` after their arrival, at
    ///                the cadence of their timestamps.
    [[nodiscard]] std::optional<EncodedVideoFrame> pop(TimePoint now, const MediaClock *playout);

    /// When pop() should be called again: the release time of the next picture, `now` when one is
    /// already due, TimePoint::max() when the buffer is empty.
    [[nodiscard]] TimePoint nextDeadline(TimePoint now, const MediaClock *playout) const;

    /// True while the decoder cannot continue without a key frame: at the start of the stream and
    /// after a picture was lost. The owner then asks the sender for one, and keeps asking, at a
    /// reasonable rate, until this returns false.
    [[nodiscard]] bool needsKeyFrame() const noexcept { return waitingForKeyFrame_; }

    /// Declares the decoding chain broken (the decoder failed on a picture).
    void invalidate();

    /// Empties the buffer and returns to the initial state.
    void reset();

    [[nodiscard]] VideoJitterStats stats() const noexcept;

private:
    [[nodiscard]] TimePoint releaseTime(const EncodedVideoFrame &frame, TimePoint now, const MediaClock *playout,
                                        bool *synchronized) const;
    void dropUntilKeyFrame();

    VideoJitterConfig config_;
    std::map<std::int64_t, EncodedVideoFrame> frames_;
    bool waitingForKeyFrame_{true};
    bool haveLast_{false};
    std::int64_t lastReleased_{0};

    /// Free-running playout: media time minus local time, set from the first picture.
    mutable bool haveLocalAnchor_{false};
    mutable MediaTicks localAnchorMedia_{0};
    mutable TimePoint localAnchorTime_{};

    VideoJitterStats stats_;
};

} // namespace cyrtc
