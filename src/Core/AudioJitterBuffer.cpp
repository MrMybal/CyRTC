#include <CyRTC/Core/JitterBuffer.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace cyrtc {

namespace {

/// The target follows the smoothed jitter with this safety factor...
constexpr double kJitterMultiplier = 2.5;
/// ...and the largest recent delay spike, which is forgotten at this rate per received packet
/// (about 10 % per second at 50 packets per second).
constexpr double kPeakDecay = 0.998;
/// Frame periods the buffer must stay too full before one frame is dropped to shrink the delay.
constexpr std::uint32_t kExcessPopsBeforeDrop = 25;

} // namespace

AudioJitterBuffer::AudioJitterBuffer(const AudioJitterConfig &config) : config_(config) {
    config_.frameDurationMs = std::max<std::uint32_t>(config_.frameDurationMs, 1);
    config_.minDelayMs = std::max(config_.minDelayMs, config_.frameDurationMs);
    config_.maxDelayMs = std::max(config_.maxDelayMs, config_.minDelayMs);
    config_.initialDelayMs = std::clamp(config_.initialDelayMs, config_.minDelayMs, config_.maxDelayMs);
    config_.maxFrames = std::max<std::size_t>(config_.maxFrames, 4);
    frameTicks_ = millisToTicks(config_.frameDurationMs);
    targetDelayMs_ = config_.initialDelayMs;
}

void AudioJitterBuffer::recycle(std::vector<std::uint8_t> &&storage) {
    constexpr std::size_t kPoolLimit = 32;
    if (storage.capacity() != 0 && pool_.size() < kPoolLimit) {
        storage.clear();
        pool_.push_back(std::move(storage));
    }
}

std::uint32_t AudioJitterBuffer::bufferedMs() const noexcept {
    if (frames_.empty()) {
        return 0;
    }
    // Counted from the playout position: a hole in front of the newest frame is still delay.
    const std::int64_t first = started_ ? nextFrame_ : frames_.begin()->first;
    const std::int64_t span = frames_.rbegin()->first - first + 1;
    return span <= 0 ? 0 : static_cast<std::uint32_t>(span) * config_.frameDurationMs;
}

void AudioJitterBuffer::updateTarget() noexcept {
    const double wanted = std::max(jitterMs_ * kJitterMultiplier, peakJitterMs_);
    const double frame = static_cast<double>(config_.frameDurationMs);
    // Whole frames: the playout can only wait in steps of one frame.
    const double rounded = std::ceil(wanted / frame) * frame;
    const double clamped =
        std::clamp(rounded, static_cast<double>(config_.minDelayMs), static_cast<double>(config_.maxDelayMs));
    targetDelayMs_ = static_cast<std::uint32_t>(clamped);
}

void AudioJitterBuffer::push(std::int64_t frameNumber, MediaTicks timestamp,
                             std::span<const std::uint8_t> payload, TimePoint arrival) {
    ++stats_.framesReceived;

    // Interarrival jitter as in RFC 3550: how much the transit time varies from packet to packet.
    // Only differences matter, so the two clocks need no common origin.
    if (!haveTransit_) {
        epoch_ = arrival;
    }
    const double arrivalMs = std::chrono::duration<double, std::milli>(arrival - epoch_).count();
    const double transitMs = arrivalMs - static_cast<double>(ticksToMicros(timestamp)) / 1000.0;
    if (haveTransit_) {
        const double deviation = std::abs(transitMs - lastTransitMs_);
        jitterMs_ += (deviation - jitterMs_) / 16.0;
        peakJitterMs_ = std::max(peakJitterMs_ * kPeakDecay, deviation);
        updateTarget();
    }
    lastTransitMs_ = transitMs;
    haveTransit_ = true;

    if (started_ && frameNumber < nextFrame_) {
        ++stats_.framesLate;
        return;
    }
    if (frames_.find(frameNumber) != frames_.end()) {
        ++stats_.framesDuplicate;
        return;
    }

    Frame frame;
    frame.timestamp = timestamp;
    if (!pool_.empty()) {
        frame.payload = std::move(pool_.back());
        pool_.pop_back();
    }
    frame.payload.assign(payload.begin(), payload.end());
    frames_.emplace(frameNumber, std::move(frame));

    // Overflow: nobody is pulling. Keep the newest audio and move the playout position to it.
    while (frames_.size() > config_.maxFrames) {
        recycle(std::move(frames_.begin()->second.payload));
        frames_.erase(frames_.begin());
        ++stats_.framesDiscarded;
        if (started_) {
            nextFrame_ = frames_.begin()->first;
            nextTimestamp_ = frames_.begin()->second.timestamp;
        }
    }
}

AudioPopResult AudioJitterBuffer::pop(TimePoint now) {
    static_cast<void>(now);
    AudioPopResult result;

    if (!started_ || buffering_) {
        // Fill up to the target before the first frame is played, so that the jitter measured so
        // far is already covered. Counted over the span of frame numbers present.
        const std::uint32_t depth =
            frames_.empty()
                ? 0
                : static_cast<std::uint32_t>(frames_.rbegin()->first - frames_.begin()->first + 1) *
                      config_.frameDurationMs;
        if (depth < targetDelayMs_) {
            result.status = AudioPopStatus::Buffering;
            return result;
        }
        started_ = true;
        buffering_ = false;
        nextFrame_ = frames_.begin()->first;
        nextTimestamp_ = frames_.begin()->second.timestamp;
        concealedMs_ = 0;
        excessPops_ = 0;
    }

    auto it = frames_.find(nextFrame_);
    if (it != frames_.end()) {
        // The network calmed down and the buffer holds more than it needs: drop one frame to give
        // the latency back. Only when the following frame is there, so the cut joins real audio.
        excessPops_ = bufferedMs() > targetDelayMs_ + 2 * config_.frameDurationMs ? excessPops_ + 1 : 0;
        // A large backlog after a stalled consumer needs rapid catch-up. Small corrections stay
        // infrequent to avoid audible cuts on a healthy stream.
        const auto dropAfter = bufferedMs() > targetDelayMs_ + 200 ? 1U : kExcessPopsBeforeDrop;
        if (excessPops_ >= dropAfter) {
            const auto following = frames_.find(nextFrame_ + 1);
            if (following != frames_.end()) {
                recycle(std::move(it->second.payload));
                frames_.erase(it);
                ++stats_.framesDiscarded;
                ++nextFrame_;
                it = following;
            }
            excessPops_ = 0;
        }

        recycle(std::move(current_.payload));
        current_ = std::move(it->second);
        frames_.erase(it);

        result.status = AudioPopStatus::Frame;
        result.frameNumber = nextFrame_;
        result.timestamp = current_.timestamp;
        result.payload = current_.payload;
        ++nextFrame_;
        nextTimestamp_ = current_.timestamp + frameTicks_;
        concealedMs_ = 0;
        ++stats_.framesPlayed;
        return result;
    }

    if (!frames_.empty()) {
        // Later frames are here, so this one is lost (or so late it no longer matters). Move on:
        // the frame that follows may carry what is needed to rebuild it.
        result.status = AudioPopStatus::Lost;
        result.frameNumber = nextFrame_;
        result.timestamp = nextTimestamp_;
        const auto following = frames_.find(nextFrame_ + 1);
        if (following != frames_.end()) {
            result.nextPayload = following->second.payload;
        }
        ++nextFrame_;
        nextTimestamp_ += frameTicks_;
        excessPops_ = 0;
        ++stats_.framesLost;
        return result;
    }

    // Nothing at all: the network is late. Conceal without moving on, so that the frame is still
    // played if it shows up; the playout delay grows by one frame, which is exactly what a network
    // slower than the current delay calls for.
    concealedMs_ += config_.frameDurationMs;
    if (concealedMs_ > config_.maxConcealmentMs) {
        // The stream stopped. Start over when it comes back.
        started_ = false;
        buffering_ = true;
        result.status = AudioPopStatus::Buffering;
        return result;
    }
    peakJitterMs_ = std::max(peakJitterMs_, static_cast<double>(targetDelayMs_ + config_.frameDurationMs));
    updateTarget();
    ++stats_.underruns;
    result.status = AudioPopStatus::Underrun;
    result.frameNumber = nextFrame_;
    result.timestamp = nextTimestamp_;
    return result;
}

void AudioJitterBuffer::reset() {
    for (auto &entry : frames_) {
        recycle(std::move(entry.second.payload));
    }
    frames_.clear();
    started_ = false;
    buffering_ = true;
    nextFrame_ = 0;
    nextTimestamp_ = 0;
    concealedMs_ = 0;
    excessPops_ = 0;
    haveTransit_ = false;
    lastTransitMs_ = 0.0;
    jitterMs_ = 0.0;
    peakJitterMs_ = 0.0;
    targetDelayMs_ = config_.initialDelayMs;
}

AudioJitterStats AudioJitterBuffer::stats() const noexcept {
    AudioJitterStats stats = stats_;
    stats.jitterMs = jitterMs_;
    stats.targetDelayMs = targetDelayMs_;
    stats.currentDelayMs = bufferedMs();
    return stats;
}

} // namespace cyrtc
