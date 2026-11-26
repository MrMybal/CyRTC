#pragma once

/// @file BitrateController.hpp
/// Chooses the bitrate of the outgoing video from what the transport reports about the link.
///
/// The controller is a small loss-based AIMD loop in the spirit of the sender side of Google
/// Congestion Control:
///
/// - loss above `lossDecreaseThreshold`: multiply the rate by (1 - loss / 2), at most once per
///   reaction time, because the effect of a cut takes a round trip to show;
/// - loss below `lossHoldThreshold`: raise the rate by `increasePerSecond`;
/// - in between: hold.
///
/// Two ceilings apply on top. A relayed session (ConnectionMode::Relayed) goes through a server
/// that someone pays for and that is shared: the rate is capped at `relayedMaxBitrateBps`. And when
/// the backend estimates the available bandwidth, the rate stays below a fraction of it.
///
/// The class holds no clock and starts no thread: RtcSession calls update() periodically.

#include <CyRTC/Core/Types.hpp>

#include <cstdint>
#include <string_view>

namespace cyrtc {

struct BitrateControllerConfig {
    std::uint32_t minBitrateBps{150'000};
    std::uint32_t maxBitrateBps{2'500'000};
    std::uint32_t startBitrateBps{800'000};

    /// Ceiling while the session is relayed.
    std::uint32_t relayedMaxBitrateBps{600'000};

    /// Loss ratios, in [0, 1], that separate "increase", "hold" and "decrease".
    double lossHoldThreshold{0.02};
    double lossDecreaseThreshold{0.10};

    /// Relative increase per second while the link is clean.
    double increasePerSecond{0.08};

    /// Share of LinkMetrics::estimatedBandwidthBps the call may use, and what is set aside in it for
    /// audio and packet overhead.
    double bandwidthShare{0.85};
    std::uint32_t reservedBitrateBps{64'000};

    /// A round-trip time above this, in milliseconds, means queues are building: the rate holds
    /// even without loss.
    double congestedRttMs{800.0};
};

/// Why the controller chose its current rate.
enum class BitrateReason : std::uint8_t {
    Initial = 0,  ///< No update yet.
    Hold,         ///< Moderate loss or high delay: unchanged.
    Increase,     ///< Clean link: probing upwards.
    LossDecrease, ///< Heavy loss: cut.
    RelayedCap,   ///< Limited by the relay ceiling.
    BandwidthCap, ///< Limited by the bandwidth estimate of the transport.
    AtMaximum,    ///< At the negotiated maximum.
};

[[nodiscard]] constexpr std::string_view toString(BitrateReason reason) noexcept {
    switch (reason) {
    case BitrateReason::Initial:
        return "Initial";
    case BitrateReason::Hold:
        return "Hold";
    case BitrateReason::Increase:
        return "Increase";
    case BitrateReason::LossDecrease:
        return "LossDecrease";
    case BitrateReason::RelayedCap:
        return "RelayedCap";
    case BitrateReason::BandwidthCap:
        return "BandwidthCap";
    case BitrateReason::AtMaximum:
        return "AtMaximum";
    }
    return "Invalid";
}

struct BitrateDecision {
    std::uint32_t bitrateBps{0};
    BitrateReason reason{BitrateReason::Initial};

    /// The loss ratio the decision was based on: the larger of what the transport measured and what
    /// the remote peer reported.
    double lossRatio{0.0};
};

/// Loss-based video bitrate control.
///
/// Thread-safety: none.
class BitrateController {
public:
    explicit BitrateController(const BitrateControllerConfig &config = {});

    /// Feeds one observation of the link and returns the rate to use from now on.
    ///
    /// @param link            IPeerSession::metrics().
    /// @param remoteLossRatio Loss of the video packets as last reported by the receiver, in
    ///                        [0, 1]; 0 when no report arrived.
    [[nodiscard]] BitrateDecision update(const LinkMetrics &link, double remoteLossRatio, TimePoint now);

    /// Narrows the range, typically to the outcome of the negotiation. The current rate is clamped
    /// into the new range.
    void setLimits(std::uint32_t minBitrateBps, std::uint32_t maxBitrateBps) noexcept;

    [[nodiscard]] std::uint32_t bitrateBps() const noexcept { return static_cast<std::uint32_t>(rate_); }
    [[nodiscard]] BitrateReason reason() const noexcept { return reason_; }
    [[nodiscard]] const BitrateControllerConfig &config() const noexcept { return config_; }

private:
    BitrateControllerConfig config_;
    double rate_;
    BitrateReason reason_{BitrateReason::Initial};
    bool haveLastUpdate_{false};
    TimePoint lastUpdate_{};
    TimePoint lastDecrease_{};
    bool haveLastDecrease_{false};
};

} // namespace cyrtc
