#include <CyRTC/Core/MediaClock.hpp>

#include <cmath>
#include <limits>

namespace cyrtc {

namespace {

constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::min();

[[nodiscard]] std::int64_t localNanos(TimePoint at) noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(at.time_since_epoch()).count();
}
[[nodiscard]] std::int64_t ticksToNanos(MediaTicks ticks) noexcept {
    return (ticks / 3) * 62500 + (ticks % 3) * 62500 / 3;
}
[[nodiscard]] MediaTicks nanosToTicks(std::int64_t nanos) noexcept {
    return (nanos / 62500) * 3 + ((nanos % 62500) * 3 + (nanos >= 0 ? 31250 : -31250)) / 62500;
}

} // namespace

MediaClock::MediaClock() noexcept : offsetNanos_(-localNanos(Clock::now())), anchoredAtNanos_(kNever) {}

const std::shared_ptr<MediaClock> &MediaClock::process() {
    static const std::shared_ptr<MediaClock> clock = std::make_shared<MediaClock>();
    return clock;
}

MediaTicks MediaClock::at(TimePoint at) const noexcept {
    return nanosToTicks(localNanos(at) + offsetNanos_.load(std::memory_order_relaxed));
}

TimePoint MediaClock::timeOf(MediaTicks mediaTime) const noexcept {
    const std::int64_t local = ticksToNanos(mediaTime) - offsetNanos_.load(std::memory_order_relaxed);
    return TimePoint{std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds{local})};
}

void MediaClock::anchor(MediaTicks mediaTime, TimePoint at, double smoothing) noexcept {
    const std::int64_t local = localNanos(at);
    const std::int64_t target = ticksToNanos(mediaTime) - local;
    const bool first = anchoredAtNanos_.load(std::memory_order_relaxed) == kNever;
    if (first || !(smoothing > 0.0)) {
        offsetNanos_.store(target, std::memory_order_relaxed);
    } else {
        const double weight = smoothing >= 1.0 ? 0.0 : 1.0 - smoothing;
        const std::int64_t current = offsetNanos_.load(std::memory_order_relaxed);
        const auto step =
            static_cast<std::int64_t>(std::llround(static_cast<double>(target - current) * weight));
        offsetNanos_.store(current + step, std::memory_order_relaxed);
    }
    anchoredAtNanos_.store(local, std::memory_order_relaxed);
}

bool MediaClock::isAnchored() const noexcept {
    return anchoredAtNanos_.load(std::memory_order_relaxed) != kNever;
}

std::chrono::microseconds MediaClock::anchorAge(TimePoint now) const noexcept {
    const std::int64_t anchoredAt = anchoredAtNanos_.load(std::memory_order_relaxed);
    if (anchoredAt == kNever) {
        return std::chrono::microseconds::max();
    }
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::nanoseconds{localNanos(now) - anchoredAt});
}

void MediaClock::reset() noexcept {
    anchoredAtNanos_.store(kNever, std::memory_order_relaxed);
}

} // namespace cyrtc
