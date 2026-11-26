#include <CyRTC/Core/BitrateController.hpp>

#include <algorithm>
#include <chrono>

namespace cyrtc {

BitrateController::BitrateController(const BitrateControllerConfig &config) : config_(config) {
    config_.minBitrateBps = std::max<std::uint32_t>(config_.minBitrateBps, 1);
    config_.maxBitrateBps = std::max(config_.maxBitrateBps, config_.minBitrateBps);
    rate_ = static_cast<double>(std::clamp(config_.startBitrateBps, config_.minBitrateBps, config_.maxBitrateBps));
}

void BitrateController::setLimits(std::uint32_t minBitrateBps, std::uint32_t maxBitrateBps) noexcept {
    config_.minBitrateBps = std::max<std::uint32_t>(minBitrateBps, 1);
    config_.maxBitrateBps = std::max(maxBitrateBps, config_.minBitrateBps);
    rate_ = std::clamp(rate_, static_cast<double>(config_.minBitrateBps), static_cast<double>(config_.maxBitrateBps));
}

BitrateDecision BitrateController::update(const LinkMetrics &link, double remoteLossRatio, TimePoint now) {
    const double loss = std::clamp(std::max(link.packetLossRatio, remoteLossRatio), 0.0, 1.0);

    // Time since the previous observation, bounded so that a long silence (video paused) does not
    // turn into one huge increase.
    double elapsed = 0.0;
    if (haveLastUpdate_) {
        elapsed = std::clamp(std::chrono::duration<double>(now - lastUpdate_).count(), 0.0, 2.0);
    }
    haveLastUpdate_ = true;
    lastUpdate_ = now;

    if (loss > config_.lossDecreaseThreshold) {
        // A cut needs a round trip (and the receiver's next report) before it shows in the loss
        // figures: cutting again before that would punish the same congestion twice.
        const auto reaction = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double, std::milli>(std::max(300.0, 2.0 * link.rttMs + 200.0)));
        if (!haveLastDecrease_ || now - lastDecrease_ >= reaction) {
            rate_ *= 1.0 - 0.5 * loss;
            haveLastDecrease_ = true;
            lastDecrease_ = now;
            reason_ = BitrateReason::LossDecrease;
        } else {
            reason_ = BitrateReason::Hold;
        }
    } else if (loss < config_.lossHoldThreshold && link.rttMs < config_.congestedRttMs) {
        rate_ *= 1.0 + config_.increasePerSecond * elapsed;
        reason_ = BitrateReason::Increase;
    } else {
        reason_ = BitrateReason::Hold;
    }

    // Ceilings, tightest wins.
    double ceiling = static_cast<double>(config_.maxBitrateBps);
    BitrateReason ceilingReason = BitrateReason::AtMaximum;
    if (link.mode == ConnectionMode::Relayed && static_cast<double>(config_.relayedMaxBitrateBps) < ceiling) {
        ceiling = static_cast<double>(config_.relayedMaxBitrateBps);
        ceilingReason = BitrateReason::RelayedCap;
    }
    if (link.estimatedBandwidthBps != 0) {
        const double usable = static_cast<double>(link.estimatedBandwidthBps) * config_.bandwidthShare -
                              static_cast<double>(config_.reservedBitrateBps);
        if (usable < ceiling) {
            ceiling = usable;
            ceilingReason = BitrateReason::BandwidthCap;
        }
    }
    if (rate_ >= ceiling) {
        rate_ = ceiling;
        if (reason_ != BitrateReason::LossDecrease) {
            reason_ = ceilingReason;
        }
    }
    // The floor wins over every ceiling: below it the picture is not worth sending.
    rate_ = std::max(rate_, static_cast<double>(config_.minBitrateBps));

    BitrateDecision decision;
    decision.bitrateBps = static_cast<std::uint32_t>(rate_);
    decision.reason = reason_;
    decision.lossRatio = loss;
    return decision;
}

} // namespace cyrtc
