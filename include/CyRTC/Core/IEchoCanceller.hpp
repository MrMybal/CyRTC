#pragma once

/// @file IEchoCanceller.hpp
/// The contract of an acoustic echo canceller (AEC).
///
/// The audio pipeline feeds it two time-aligned mono streams, frame by frame: what is about to come
/// out of the loudspeaker (the render, or far-end, reference) and what the microphone picked up. The
/// canceller removes from the microphone signal the part that is an echo of the reference.
///
/// CyRTC::Audio provides an implementation (EchoCanceller, see Audio/EchoCanceller.hpp). An
/// application plugs another one, a platform AEC for example, through
/// AudioPipelineConfig::echoCanceller.

#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace cyrtc {

struct EchoCancellerConfig {
    std::uint32_t sampleRate{48000};

    /// Samples per call to process(). The pipeline uses 10 ms frames.
    std::size_t frameSamples{480};

    /// Length of the echo path the canceller models, in milliseconds: the acoustic delay between
    /// loudspeaker and microphone plus the reverberation worth removing.
    std::uint32_t tailMs{64};

    /// Known constant delay between the reference and its echo in the microphone signal (output and
    /// input latency of the audio device), in milliseconds. It shortens the tail the canceller
    /// must model. 0 when unknown.
    std::uint32_t referenceDelayMs{0};
};

struct EchoCancellerStats {
    /// Echo return loss enhancement, in dB: how much quieter the echo is after cancellation.
    double erleDb{0.0};

    /// Both ends are talking: adaptation is frozen to protect the echo path estimate.
    bool doubleTalk{false};

    /// The far end is active and the canceller is learning the echo path.
    bool adapting{false};
};

/// An acoustic echo canceller working on mono float frames.
///
/// Thread-safety: none. prepare() is called before the audio starts; process(), reset() and stats()
/// are then called from the audio processing thread of the pipeline, which is not the device
/// callback: an implementation may take locks, but must not allocate in process().
class IEchoCanceller {
public:
    virtual ~IEchoCanceller() = default;
    IEchoCanceller(const IEchoCanceller &) = delete;
    IEchoCanceller &operator=(const IEchoCanceller &) = delete;

    /// Allocates the canceller for a stream format. May be called again to change it.
    /// @return success, or InvalidArgument, NotSupported for a format the backend cannot handle,
    ///         or OutOfMemory.
    virtual Status prepare(const EchoCancellerConfig &config) = 0;

    /// Processes one frame.
    ///
    /// @param render  The far-end reference for this frame, frameSamples samples.
    /// @param capture The microphone frame, frameSamples samples.
    /// @param output  The microphone frame with the echo removed, frameSamples samples. May alias
    ///                `capture`.
    ///
    /// When the canceller is not prepared or a size is wrong, `capture` is copied to `output`.
    virtual void process(std::span<const float> render, std::span<const float> capture,
                         std::span<float> output) noexcept = 0;

    /// Forgets the echo path, for example after the audio device changed.
    virtual void reset() noexcept = 0;

    [[nodiscard]] virtual EchoCancellerStats stats() const noexcept = 0;

protected:
    IEchoCanceller() = default;
};

} // namespace cyrtc
