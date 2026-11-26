#include <CyRTC/Core/IAudioCodec.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace cyrtc {

namespace {

// G.711 mu-law companding (ITU-T G.711), applied per sample at the stream rate instead of 8 kHz.

constexpr int kBias = 0x84;
constexpr int kClip = 32635;

[[nodiscard]] std::uint8_t linearToMulaw(int sample) noexcept {
    const int sign = sample < 0 ? 0x80 : 0x00;
    int magnitude = sample < 0 ? -sample : sample;
    magnitude = std::min(magnitude, kClip) + kBias;
    int exponent = 7;
    for (int mask = 0x4000; (magnitude & mask) == 0 && exponent > 0; mask >>= 1) {
        --exponent;
    }
    const int mantissa = (magnitude >> (exponent + 3)) & 0x0F;
    return static_cast<std::uint8_t>(~(sign | (exponent << 4) | mantissa));
}

[[nodiscard]] int mulawToLinear(std::uint8_t code) noexcept {
    const int value = ~code & 0xFF;
    const int exponent = (value >> 4) & 0x07;
    const int mantissa = value & 0x0F;
    const int magnitude = (((mantissa << 3) + kBias) << exponent) - kBias;
    return (value & 0x80) != 0 ? -magnitude : magnitude;
}

/// Decoding table: 256 floats, built once.
[[nodiscard]] const std::array<float, 256> &decodeTable() noexcept {
    static const std::array<float, 256> table = [] {
        std::array<float, 256> values{};
        for (std::size_t code = 0; code < values.size(); ++code) {
            values[code] = static_cast<float>(mulawToLinear(static_cast<std::uint8_t>(code))) / 32768.0F;
        }
        return values;
    }();
    return table;
}

class PcmuEncoder final : public IAudioEncoder {
public:
    explicit PcmuEncoder(std::size_t frameValues) : frameValues_(frameValues) {}

    [[nodiscard]] std::size_t maxPayloadSize() const noexcept override { return frameValues_; }

    [[nodiscard]] Result<std::size_t> encode(std::span<const float> pcm, std::span<std::uint8_t> output) override {
        if (pcm.size() != frameValues_ || output.size() < frameValues_) {
            return RtcError::InvalidArgument;
        }
        for (std::size_t i = 0; i < frameValues_; ++i) {
            const float clamped = std::clamp(pcm[i], -1.0F, 1.0F);
            output[i] = linearToMulaw(static_cast<int>(std::lround(clamped * 32767.0F)));
        }
        return frameValues_;
    }

    // One byte per sample: there is no rate to control and no redundancy to tune.
    Status setBitrate(std::uint32_t) override { return {}; }
    Status setExpectedPacketLoss(float) override { return {}; }

private:
    std::size_t frameValues_;
};

class PcmuDecoder final : public IAudioDecoder {
public:
    PcmuDecoder(std::size_t frameSamples, std::size_t channels)
        : frameSamples_(frameSamples), last_(frameSamples * channels, 0.0F) {}

    [[nodiscard]] Result<std::size_t> decode(std::span<const std::uint8_t> payload, std::span<float> pcm) override {
        if (payload.size() != last_.size() || pcm.size() < last_.size()) {
            return RtcError::CodecFailure;
        }
        const std::array<float, 256> &table = decodeTable();
        for (std::size_t i = 0; i < payload.size(); ++i) {
            pcm[i] = table[payload[i]];
        }
        std::copy_n(pcm.begin(), last_.size(), last_.begin());
        concealGain_ = 1.0F;
        return frameSamples_;
    }

    [[nodiscard]] Result<std::size_t> conceal(std::span<float> pcm) override {
        if (pcm.size() < last_.size()) {
            return RtcError::InvalidArgument;
        }
        // Repeat the last frame, quieter each time: a short gap is masked, a long one fades to
        // silence instead of buzzing.
        const float from = concealGain_;
        const float to = concealGain_ * 0.5F;
        const float step = (to - from) / static_cast<float>(last_.size());
        float gain = from;
        for (std::size_t i = 0; i < last_.size(); ++i) {
            pcm[i] = last_[i] * gain;
            gain += step;
        }
        concealGain_ = to < 0.01F ? 0.0F : to;
        return frameSamples_;
    }

    void reset() noexcept override {
        std::fill(last_.begin(), last_.end(), 0.0F);
        concealGain_ = 1.0F;
    }

private:
    std::size_t frameSamples_;
    std::vector<float> last_;
    float concealGain_{1.0F};
};

class PcmuCodec final : public IAudioCodec {
public:
    PcmuCodec() {
        info_.name = "pcmu";
        info_.sampleRate = 48000;
        info_.channels = 1;
        info_.frameDurationMs = 20;
        info_.defaultBitrateBps = 384000;
        info_.maxBitrateBps = 384000;
        info_.hasPacketLossConcealment = false;
        info_.hasForwardErrorCorrection = false;
    }

    [[nodiscard]] const AudioCodecInfo &info() const noexcept override { return info_; }

    [[nodiscard]] Result<std::unique_ptr<IAudioEncoder>> createEncoder(const AudioEncoderConfig &config) override {
        if (!accepts(config.sampleRate, config.channels, config.frameDurationMs)) {
            return RtcError::NotSupported;
        }
        return std::unique_ptr<IAudioEncoder>(std::make_unique<PcmuEncoder>(info_.frameSamples() * info_.channels));
    }

    [[nodiscard]] Result<std::unique_ptr<IAudioDecoder>> createDecoder(const AudioDecoderConfig &config) override {
        if (!accepts(config.sampleRate, config.channels, config.frameDurationMs)) {
            return RtcError::NotSupported;
        }
        return std::unique_ptr<IAudioDecoder>(std::make_unique<PcmuDecoder>(info_.frameSamples(), info_.channels));
    }

private:
    [[nodiscard]] bool accepts(std::uint32_t sampleRate, std::uint8_t channels, std::uint16_t frameMs) const noexcept {
        return sampleRate == info_.sampleRate && channels == info_.channels && frameMs == info_.frameDurationMs;
    }

    AudioCodecInfo info_;
};

} // namespace

std::shared_ptr<IAudioCodec> createPcmuCodec() {
    return std::make_shared<PcmuCodec>();
}

} // namespace cyrtc
