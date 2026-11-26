#pragma once

/// @file MediaClock.hpp
/// The master clock of audio/video synchronization.
///
/// A MediaClock maps the local monotonic clock onto a media timeline (ticks of kMediaClockRate). It
/// is used in two places:
///
/// - On the sending side, one clock stamps everything a peer sends. The audio pipeline is its
///   master: it re-anchors the clock on the sample count of the microphone, so that the video
///   timestamps taken from the same clock follow the audio device and not the system timer.
/// - On the receiving side, each call owns one clock per remote peer (RtcSession::playoutClock()).
///   The audio pipeline anchors it on the audio it is actually playing; the video jitter buffer
///   reads it to release each picture when the matching sound comes out of the loudspeaker.
///
/// Until it is anchored a clock runs freely from the moment it was created.

#include <CyRTC/Core/Types.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>

namespace cyrtc {

/// A media timeline tied to the local monotonic clock.
///
/// Thread-safety: every method may be called concurrently from any thread. Reads and writes are
/// wait-free (two atomics), so the clock may be read from a real-time audio callback.
class MediaClock {
public:
    /// A free-running clock whose media time is 0 now.
    MediaClock() noexcept;

    /// The clock that stamps the media this process sends, shared by default by every pipeline so
    /// that audio and video of one peer live on the same timeline.
    [[nodiscard]] static const std::shared_ptr<MediaClock> &process();

    /// Media time at the local instant `at`.
    [[nodiscard]] MediaTicks at(TimePoint at) const noexcept;

    /// Media time now.
    [[nodiscard]] MediaTicks now() const noexcept { return at(Clock::now()); }

    /// Local instant at which the clock reaches (or reached) `mediaTime`.
    [[nodiscard]] TimePoint timeOf(MediaTicks mediaTime) const noexcept;

    /// States that the media time was `mediaTime` at the local instant `at`.
    ///
    /// `smoothing` in [0, 1) filters the correction: 0 jumps to the new mapping at once; 0.9 moves a
    /// tenth of the way, which hides the scheduling jitter of the thread that calls anchor() while
    /// still following a slow drift. The first anchor always jumps.
    void anchor(MediaTicks mediaTime, TimePoint at, double smoothing = 0.0) noexcept;

    /// True once anchor() has been called since construction or reset().
    [[nodiscard]] bool isAnchored() const noexcept;

    /// Time elapsed since the last anchor() at `now`. A very large value when never anchored.
    /// A playout clock whose anchor is old is no longer driven by audio.
    [[nodiscard]] std::chrono::microseconds anchorAge(TimePoint now) const noexcept;

    /// Returns to the free-running, un-anchored state, keeping the current media time.
    void reset() noexcept;

private:
    /// Media nanoseconds minus local nanoseconds; preserves the sub-microsecond clock phase.
    std::atomic<std::int64_t> offsetNanos_;
    /// Local nanoseconds of the last anchor, or kNever.
    std::atomic<std::int64_t> anchoredAtNanos_;
};

} // namespace cyrtc
