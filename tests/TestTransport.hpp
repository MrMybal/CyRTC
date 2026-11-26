#pragma once

/// Transport fixtures shared by the integration tests: two peers connected through the in-memory
/// backend of CyTransport, and a decorator that makes a perfect loopback session behave like a real
/// link (loss, relays, small datagrams).

#include "TestSupport.hpp"

#include <CyTransport/CyTransport.hpp>
#include <CyTransport/Loopback/LoopbackBackend.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <utility>

namespace cyrtctest {

/// "alice" and "bob" on one loopback hub, with an established transport session between them.
/// Destroying the link shuts both backends down, which waits for their callbacks to return: declare
/// it after the objects those callbacks use.
struct LoopbackLink {
    explicit LoopbackLink(const cytransport::loopback::LoopbackOptions &options = {}) {
        using namespace cytransport;
        hub = loopback::createLoopbackHub();
        alice = loopback::createLoopbackBackend(hub, loopback::makeLoopbackPeerId("alice"), options);
        bob = loopback::createLoopbackBackend(hub, loopback::makeLoopbackPeerId("bob"), options);
    }

    ~LoopbackLink() {
        alice->shutdown();
        bob->shutdown();
    }

    /// Connects alice to bob. Call it after bob registered its protocol handlers.
    /// @return false when the session could not be established.
    [[nodiscard]] bool connect() {
        using namespace cytransport;
        if (!bob->listen()) {
            return false;
        }
        auto promise = std::make_shared<std::promise<Result<std::shared_ptr<IPeerSession>>>>();
        auto future = promise->get_future();
        ConnectOptions options;
        options.peer = bob->localPeerId();
        const Status started =
            alice->connect(options, [promise](Result<std::shared_ptr<IPeerSession>> result) {
                promise->set_value(std::move(result));
            });
        if (!started || future.wait_for(std::chrono::seconds{5}) != std::future_status::ready) {
            return false;
        }
        Result<std::shared_ptr<IPeerSession>> result = future.get();
        if (!result) {
            return false;
        }
        aliceSession = std::move(result).value();
        // The accepting side learns about the session on its own thread: give it a moment.
        for (int attempt = 0; attempt < 500 && !bobSession; ++attempt) {
            bobSession = bob->findSession(alice->localPeerId());
            if (!bobSession) {
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
        }
        return bobSession != nullptr;
    }

    std::shared_ptr<cytransport::loopback::LoopbackHub> hub;
    std::shared_ptr<cytransport::ITransportBackend> alice;
    std::shared_ptr<cytransport::ITransportBackend> bob;
    std::shared_ptr<cytransport::IPeerSession> aliceSession; ///< Alice's end of the session.
    std::shared_ptr<cytransport::IPeerSession> bobSession;   ///< Bob's end of the session.
};

/// Wraps a transport session and bends what the layer above sees of it.
///
/// - setDropFilter(): datagrams for which the filter returns true vanish on the way out, and are
///   reported as sent, like on a lossy network.
/// - setMetricsFilter(): rewrites the link metrics (relay, loss, bandwidth).
/// - setMaxDatagramSize(): shrinks the datagram size the session announces.
class FilteredPeerSession final : public cytransport::IPeerSession {
public:
    using DropFilter = std::function<bool(std::uint8_t channel, std::span<const std::uint8_t> payload)>;
    using MetricsFilter = std::function<void(cytransport::LinkMetrics &metrics)>;

    explicit FilteredPeerSession(std::shared_ptr<cytransport::IPeerSession> inner)
        : inner_(std::move(inner)) {}

    void setDropFilter(DropFilter filter) {
        const std::lock_guard lock(mutex_);
        drop_ = std::move(filter);
    }
    void setMetricsFilter(MetricsFilter filter) {
        const std::lock_guard lock(mutex_);
        metrics_ = std::move(filter);
    }
    void setMaxDatagramSize(std::size_t size) {
        const std::lock_guard lock(mutex_);
        maxDatagramSize_ = size;
    }

    /// Size of the largest datagram that went through sendDatagram().
    [[nodiscard]] std::size_t largestDatagram() const {
        const std::lock_guard lock(mutex_);
        return largestDatagram_;
    }
    [[nodiscard]] std::size_t datagramsDropped() const {
        const std::lock_guard lock(mutex_);
        return dropped_;
    }

    [[nodiscard]] cytransport::PeerId localPeerId() const noexcept override { return inner_->localPeerId(); }
    [[nodiscard]] cytransport::PeerId remotePeerId() const noexcept override {
        return inner_->remotePeerId();
    }
    [[nodiscard]] bool isConnected() const noexcept override { return inner_->isConnected(); }

    [[nodiscard]] cytransport::LinkMetrics metrics() const override {
        cytransport::LinkMetrics metrics = inner_->metrics();
        const std::lock_guard lock(mutex_);
        if (metrics_) {
            metrics_(metrics);
        }
        return metrics;
    }

    cytransport::Result<std::shared_ptr<cytransport::IStream>>
    openStream(std::string_view protocolId, cytransport::StreamPriority priority) override {
        return inner_->openStream(protocolId, priority);
    }

    cytransport::Status sendDatagram(std::uint8_t channelId, std::span<const std::uint8_t> payload) override {
        {
            const std::lock_guard lock(mutex_);
            if (maxDatagramSize_ != 0 && payload.size() > maxDatagramSize_) {
                return cytransport::TransportError::MessageTooLarge;
            }
            largestDatagram_ = std::max(largestDatagram_, payload.size());
            if (drop_ && drop_(channelId, payload)) {
                ++dropped_;
                return {};
            }
        }
        return inner_->sendDatagram(channelId, payload);
    }

    [[nodiscard]] std::size_t maxDatagramSize() const noexcept override {
        const std::size_t real = inner_->maxDatagramSize();
        const std::lock_guard lock(mutex_);
        return maxDatagramSize_ != 0 ? std::min(maxDatagramSize_, real) : real;
    }

    void setDatagramHandler(std::uint8_t channelId, cytransport::DatagramHandler handler) override {
        inner_->setDatagramHandler(channelId, std::move(handler));
    }

    void close() override { inner_->close(); }

private:
    std::shared_ptr<cytransport::IPeerSession> inner_;
    mutable std::mutex mutex_;
    DropFilter drop_;
    MetricsFilter metrics_;
    std::size_t maxDatagramSize_{0};
    std::size_t largestDatagram_{0};
    std::size_t dropped_{0};
};

} // namespace cyrtctest
