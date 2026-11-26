#include <CyRTC/Core/JitterBuffer.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

namespace cyrtc {

namespace {

[[nodiscard]] Clock::duration ticksToDuration(MediaTicks ticks) noexcept {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::microseconds{ticksToMicros(ticks)});
}

} // namespace

VideoJitterBuffer::VideoJitterBuffer(const VideoJitterConfig &config) : config_(config) {
    config_.maxFrames = std::max<std::size_t>(config_.maxFrames, 2);
    config_.maxDelayMs = std::max(config_.maxDelayMs, config_.targetDelayMs);
}

void VideoJitterBuffer::push(EncodedVideoFrame frame) {
    ++stats_.framesReceived;
    if (haveLast_ && frame.frameNumber <= lastReleased_) {
        ++stats_.framesDropped; // Late duplicate, or older than what was already shown.
        return;
    }
    if (frames_.find(frame.frameNumber) != frames_.end()) {
        ++stats_.framesDropped;
        return;
    }

    if (frame.keyFrame && waitingForKeyFrame_) {
        // The repair has arrived. Whatever precedes it can never be decoded.
        const auto end = frames_.lower_bound(frame.frameNumber);
        stats_.framesDropped += static_cast<std::uint64_t>(std::distance(frames_.begin(), end));
        frames_.erase(frames_.begin(), end);
        waitingForKeyFrame_ = false;
        haveLast_ = false;
    }

    const std::int64_t number = frame.frameNumber;
    frames_.emplace(number, std::move(frame));

    if (frames_.size() > config_.maxFrames) {
        // The decoding side fell behind. Jump to the newest key frame, or wait for one.
        dropUntilKeyFrame();
    }
}

void VideoJitterBuffer::dropUntilKeyFrame() {
    auto newestKey = frames_.end();
    for (auto it = frames_.begin(); it != frames_.end(); ++it) {
        if (it->second.keyFrame) {
            newestKey = it;
        }
    }
    if (newestKey != frames_.end() && newestKey != frames_.begin()) {
        stats_.framesDropped += static_cast<std::uint64_t>(std::distance(frames_.begin(), newestKey));
        frames_.erase(frames_.begin(), newestKey);
        haveLast_ = false;
        return;
    }
    if (newestKey == frames_.begin() && newestKey != frames_.end()) {
        // The chain already starts on a key frame: drop its tail instead, the newest pictures.
        while (frames_.size() > config_.maxFrames) {
            frames_.erase(std::prev(frames_.end()));
            ++stats_.framesDropped;
        }
        waitingForKeyFrame_ = true; // The chain is cut after what was kept.
        ++stats_.chainBreaks;
        return;
    }
    stats_.framesDropped += frames_.size();
    frames_.clear();
    if (!waitingForKeyFrame_) {
        waitingForKeyFrame_ = true;
        ++stats_.chainBreaks;
    }
}

TimePoint VideoJitterBuffer::releaseTime(const EncodedVideoFrame &frame, TimePoint now,
                                         const MediaClock *playout, bool *synchronized) const {
    const auto maxDelay = std::chrono::milliseconds{config_.maxDelayMs};
    const auto targetDelay = std::chrono::milliseconds{config_.targetDelayMs};

    // Audio drives the playout clock: show the picture when its sound is heard.
    if (playout != nullptr && playout->isAnchored() &&
        playout->anchorAge(now) <= std::chrono::milliseconds{config_.audioSyncMaxAgeMs}) {
        const TimePoint due = playout->timeOf(frame.timestamp);
        // A due time far in the future means the two streams are not on the same timeline (or the
        // audio buffer is absurdly deep): better to show the picture than to honour that clock.
        if (due <= now + maxDelay) {
            if (synchronized != nullptr) {
                *synchronized = true;
            }
            haveLocalAnchor_ = false; // Free-running restarts cleanly if audio stops.
            return due;
        }
    }

    // No audio: play at the cadence of the timestamps, a fixed delay after arrival.
    if (synchronized != nullptr) {
        *synchronized = false;
    }
    if (!haveLocalAnchor_) {
        haveLocalAnchor_ = true;
        localAnchorMedia_ = frame.timestamp;
        localAnchorTime_ = frame.arrival + targetDelay;
    }
    TimePoint due = localAnchorTime_ + ticksToDuration(frame.timestamp - localAnchorMedia_);
    // The stream jumped (pause, clock change) or drifted: its slot is long gone, or absurdly far.
    // Start the cadence again from this picture.
    if (due + maxDelay < frame.arrival || due > frame.arrival + maxDelay) {
        localAnchorMedia_ = frame.timestamp;
        localAnchorTime_ = frame.arrival + targetDelay;
        due = localAnchorTime_;
    }
    return due;
}

std::optional<EncodedVideoFrame> VideoJitterBuffer::pop(TimePoint now, const MediaClock *playout) {
    while (!frames_.empty()) {
        const auto it = frames_.begin();
        EncodedVideoFrame &frame = it->second;

        if (!frame.keyFrame) {
            if (waitingForKeyFrame_) {
                ++stats_.framesDropped;
                frames_.erase(it);
                continue;
            }
            if (!haveLast_ || frame.frameNumber != lastReleased_ + 1) {
                // Its predecessor is missing. It may only be reordered: give it a moment.
                if (now - frame.arrival < std::chrono::milliseconds{config_.reorderWaitMs}) {
                    return std::nullopt;
                }
                waitingForKeyFrame_ = true;
                ++stats_.chainBreaks;
                continue;
            }
        }

        bool synchronized = false;
        if (releaseTime(frame, now, playout, &synchronized) > now) {
            return std::nullopt;
        }

        EncodedVideoFrame released = std::move(frame);
        frames_.erase(it);
        lastReleased_ = released.frameNumber;
        haveLast_ = true;
        waitingForKeyFrame_ = false;
        ++stats_.framesReleased;
        stats_.audioSynchronized = synchronized;
        return released;
    }
    return std::nullopt;
}

TimePoint VideoJitterBuffer::nextDeadline(TimePoint now, const MediaClock *playout) const {
    if (frames_.empty()) {
        return TimePoint::max();
    }
    const EncodedVideoFrame &frame = frames_.begin()->second;
    if (!frame.keyFrame) {
        if (waitingForKeyFrame_) {
            return now; // pop() has frames to discard.
        }
        if (!haveLast_ || frame.frameNumber != lastReleased_ + 1) {
            const TimePoint giveUp = frame.arrival + std::chrono::milliseconds{config_.reorderWaitMs};
            return std::max(giveUp, now);
        }
    }
    return std::max(releaseTime(frame, now, playout, nullptr), now);
}

void VideoJitterBuffer::invalidate() {
    if (!waitingForKeyFrame_) {
        waitingForKeyFrame_ = true;
        ++stats_.chainBreaks;
    }
}

void VideoJitterBuffer::reset() {
    frames_.clear();
    waitingForKeyFrame_ = true;
    haveLast_ = false;
    lastReleased_ = 0;
    haveLocalAnchor_ = false;
}

VideoJitterStats VideoJitterBuffer::stats() const noexcept {
    VideoJitterStats stats = stats_;
    stats.framesBuffered = static_cast<std::uint32_t>(frames_.size());
    stats.waitingForKeyFrame = waitingForKeyFrame_;
    return stats;
}

} // namespace cyrtc
