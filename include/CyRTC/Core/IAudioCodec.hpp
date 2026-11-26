#pragma once

/// @file IAudioCodec.hpp
/// The contract of an audio codec: a description, an encoder factory and a decoder factory.
///
/// CyRTC::Audio provides Opus (createOpusCodec()); CyRTC::Core provides a dependency-free fallback
/// (createPcmuCodec()) so that a call can be established without any third-party library. An
/// application adds its own codec by implementing these three interfaces and listing the codec in
/// AudioPipelineConfig::codecs.
///
/// Samples are 32-bit floats in [-1, 1], interleaved when there is more than one channel.

#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace cyrtc {

/// What a codec is and what it can do. Also the unit of audio negotiation: two peers can talk when
/// they both list a codec with the same name, sample rate and channel count.
struct AudioCodecInfo {
    /// Name used on the wire, lower case, for example "opus" or "pcmu".
    std::string name;

    std::uint32_t sampleRate{48000};
    std::uint8_t channels{1};

    /// Duration of one encoded frame, in milliseconds.
    std::uint16_t frameDurationMs{20};

    /// Bitrate used when nothing else is asked for, and upper bound accepted by the encoder.
    std::uint32_t defaultBitrateBps{32000};
    std::uint32_t maxBitrateBps{128000};

    /// The decoder synthesizes a missing frame itself (IAudioDecoder::conceal()).
    bool hasPacketLossConcealment{false};

    /// A frame carries a low-bitrate copy of the previous one (IAudioDecoder::recover()).
    bool hasForwardErrorCorrection{false};

    /// Samples per channel in one frame.
    [[nodiscard]] constexpr std::size_t frameSamples() const noexcept {
        return static_cast<std::size_t>(sampleRate) * frameDurationMs / 1000;
    }
};

struct AudioEncoderConfig {
    std::uint32_t sampleRate{48000};
    std::uint8_t channels{1};
    std::uint16_t frameDurationMs{20};
    std::uint32_t bitrateBps{32000};

    /// Embed forward error correction when the codec supports it.
    bool forwardErrorCorrection{true};

    /// Stop sending during silence when the codec supports it.
    bool discontinuousTransmission{false};

    /// Loss the encoder should protect against, in [0, 1]. Tunes the amount of FEC.
    float expectedPacketLoss{0.05F};
};

struct AudioDecoderConfig {
    std::uint32_t sampleRate{48000};
    std::uint8_t channels{1};
    std::uint16_t frameDurationMs{20};
};

/// Compresses frames of PCM. One instance serves one stream.
///
/// Thread-safety: none. The owner calls every method from one thread at a time.
class IAudioEncoder {
public:
    virtual ~IAudioEncoder() = default;
    IAudioEncoder(const IAudioEncoder &) = delete;
    IAudioEncoder &operator=(const IAudioEncoder &) = delete;

    /// Largest payload encode() can produce, in bytes: the size `output` must have.
    [[nodiscard]] virtual std::size_t maxPayloadSize() const noexcept = 0;

    /// Encodes exactly one frame.
    ///
    /// @param pcm    frameSamples * channels interleaved samples.
    /// @param output Destination, at least maxPayloadSize() bytes.
    /// @return the number of bytes written (0 when the codec decided to send nothing: DTX),
    ///         or InvalidArgument for a wrong frame size, or CodecFailure.
    [[nodiscard]] virtual Result<std::size_t> encode(std::span<const float> pcm,
                                                     std::span<std::uint8_t> output) = 0;

    /// Changes the target bitrate. Takes effect on the next frame.
    virtual Status setBitrate(std::uint32_t bitrateBps) = 0;

    /// Tells the encoder how lossy the link currently is, in [0, 1].
    virtual Status setExpectedPacketLoss(float lossRatio) = 0;

protected:
    IAudioEncoder() = default;
};

/// Decompresses frames of PCM and conceals the missing ones. One instance serves one stream.
///
/// Thread-safety: none. The owner calls every method from one thread at a time.
class IAudioDecoder {
public:
    virtual ~IAudioDecoder() = default;
    IAudioDecoder(const IAudioDecoder &) = delete;
    IAudioDecoder &operator=(const IAudioDecoder &) = delete;

    /// Decodes one received frame.
    ///
    /// @param payload Bytes produced by the matching encoder.
    /// @param pcm     Destination, frameSamples * channels samples.
    /// @return the number of samples per channel written, or CodecFailure (the caller then
    ///         conceals the frame).
    [[nodiscard]] virtual Result<std::size_t> decode(std::span<const std::uint8_t> payload,
                                                     std::span<float> pcm) = 0;

    /// Produces one frame in place of a lost one (packet loss concealment). A codec without PLC
    /// writes a faded repetition or silence.
    [[nodiscard]] virtual Result<std::size_t> conceal(std::span<float> pcm) = 0;

    /// Rebuilds a lost frame from the redundancy carried by the frame that follows it (forward
    /// error correction). The default has no redundancy to use and conceals.
    [[nodiscard]] virtual Result<std::size_t> recover(std::span<const std::uint8_t> nextPayload,
                                                      std::span<float> pcm) {
        static_cast<void>(nextPayload);
        return conceal(pcm);
    }

    /// Forgets the decoding history, for example after a long interruption.
    virtual void reset() noexcept = 0;

protected:
    IAudioDecoder() = default;
};

/// An audio codec: describes itself and creates encoders and decoders.
///
/// Thread-safety: info() and the two factories may be called concurrently from any thread.
class IAudioCodec {
public:
    virtual ~IAudioCodec() = default;
    IAudioCodec(const IAudioCodec &) = delete;
    IAudioCodec &operator=(const IAudioCodec &) = delete;

    [[nodiscard]] virtual const AudioCodecInfo &info() const noexcept = 0;

    /// @return an encoder, or NotSupported when the codec cannot work with this configuration,
    ///         or CodecFailure.
    [[nodiscard]] virtual Result<std::unique_ptr<IAudioEncoder>>
    createEncoder(const AudioEncoderConfig &config) = 0;

    [[nodiscard]] virtual Result<std::unique_ptr<IAudioDecoder>>
    createDecoder(const AudioDecoderConfig &config) = 0;

protected:
    IAudioCodec() = default;
};

/// The built-in fallback codec, "pcmu": G.711 mu-law companding applied at 48 kHz mono, 20 ms
/// frames, 8 bits per sample (384 kbit/s). No dependency, no patent, no look-ahead; its concealment
/// repeats the last frame with a fade. It exists so that two builds without Opus can still talk and
/// so that tests need no third-party library. Prefer Opus on real links.
[[nodiscard]] std::shared_ptr<IAudioCodec> createPcmuCodec();

} // namespace cyrtc
