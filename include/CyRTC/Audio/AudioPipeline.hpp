#pragma once

#include <CyRTC/Core/IAudioCodec.hpp>
#include <CyRTC/Core/IEchoCanceller.hpp>
#include <CyRTC/Core/JitterBuffer.hpp>
#include <CyRTC/Core/RtcSession.hpp>
#include <cydsp/core/AudioBlock.h>
#include <memory>
#include <string>
#include <vector>

namespace cyrtc {
struct AudioPipelineConfig {
    /// Empty selects Opus when available, followed by the built-in mu-law fallback.
    /// This pipeline accepts 48 kHz mono codecs with 20 ms frames.
    std::vector<std::shared_ptr<IAudioCodec>> codecs;
    std::shared_ptr<IEchoCanceller> echoCanceller;
    bool echoCancellation{true};
    /// Open CyAudioCore devices at start(). False integrates with an existing host callback.
    bool useDevices{true};
    std::string inputDeviceId;
    std::string outputDeviceId;
    std::uint32_t bitrateBps{32000};
    AudioJitterConfig jitter{};
    EchoCancellerConfig echo{};
    std::shared_ptr<MediaClock> clock{MediaClock::process()};
};

struct AudioPipelineStats {
    std::uint64_t captureBlocksDropped{0};
    std::uint64_t renderUnderruns{0};
    std::uint64_t framesEncoded{0};
    std::uint64_t framesDecoded{0};
    std::uint64_t framesConcealed{0};
    std::uint64_t codecErrors{0};
};

/// One microphone, one mixed loudspeaker output and any number of remote participants.
/// The worker owns AEC/codecs/jitter buffers. The device callback only touches preallocated CyDSP
/// SPSC queues and lock-free atomics; it never calls the network or takes a mutex.
///
/// Lifecycle (start/stop/destruction) must be serialized on a control thread. Stop the host's
/// callback before stop() when useDevices=false. Session handlers and stats() are thread-safe.
class AudioPipeline final : public IAudioSessionHandler, public std::enable_shared_from_this<AudioPipeline> {
public:
    [[nodiscard]] static Result<std::shared_ptr<AudioPipeline>> create(AudioPipelineConfig config = {});
    ~AudioPipeline() override;
    Status attach(const std::shared_ptr<RtcSession> &session);
    Status start();
    void stop();
    [[nodiscard]] bool isRunning() const noexcept;
    void setMuted(bool muted) noexcept;
    [[nodiscard]] AudioPipelineStats stats() const noexcept;

    /// Host/device callback at 48 kHz. Arbitrary frame counts and planar channel counts are
    /// accepted. Adds the remote mono mix to every render channel and feeds the ACTUAL summed
    /// output to AEC. Initialize render to silence when no host audio should be mixed in.
    /// Exactly one callback thread may call this. Capture and render must have equal frame counts;
    /// an empty capture channel set represents silence. No allocations, locks or user callbacks.
    void processAudio(cydsp::AudioBlock<const float> capture, cydsp::AudioBlock<float> render) noexcept;

    std::vector<AudioCapability> audioCapabilities() override;
    void onAudioNegotiated(const std::shared_ptr<RtcSession> &, const AudioStreamParameters &) override;
    void onAudioFrame(const std::shared_ptr<RtcSession> &, const ReceivedAudioFrame &) override;
    void onSessionClosed(const std::shared_ptr<RtcSession> &) override;

private:
    struct Impl;
    explicit AudioPipeline(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
} // namespace cyrtc
