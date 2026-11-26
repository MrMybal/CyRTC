#include <CyRTC/Audio/OpusCodec.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#if CYRTC_HAVE_OPUS
#    include <opus.h>
#endif

namespace cyrtc {
bool isOpusAvailable() noexcept {
    return CYRTC_HAVE_OPUS != 0;
}
#if CYRTC_HAVE_OPUS
namespace {
constexpr int kFrameSamples = 960;
class Encoder final : public IAudioEncoder {
public:
    explicit Encoder(OpusEncoder *state) : state_(state) {}
    ~Encoder() override { opus_encoder_destroy(state_); }
    std::size_t maxPayloadSize() const noexcept override { return 1275; }
    Result<std::size_t> encode(std::span<const float> pcm, std::span<std::uint8_t> output) override {
        if (pcm.size() != kFrameSamples || output.size() < maxPayloadSize())
            return RtcError::InvalidArgument;
        const auto result = opus_encode_float(state_, pcm.data(), kFrameSamples, output.data(),
                                              static_cast<opus_int32>(maxPayloadSize()));
        if (result < 0)
            return RtcError::CodecFailure;
        return static_cast<std::size_t>(result);
    }
    Status setBitrate(std::uint32_t bitrate) override {
        if (bitrate < 6000 || bitrate > 128000)
            return RtcError::InvalidArgument;
        return opus_encoder_ctl(state_, OPUS_SET_BITRATE(static_cast<int>(bitrate))) == OPUS_OK
                   ? Status{}
                   : Status{RtcError::CodecFailure};
    }
    Status setExpectedPacketLoss(float loss) override {
        if (!std::isfinite(loss) || loss < 0 || loss > 1)
            return RtcError::InvalidArgument;
        return opus_encoder_ctl(state_, OPUS_SET_PACKET_LOSS_PERC(static_cast<int>(loss * 100.0F))) == OPUS_OK
                   ? Status{}
                   : Status{RtcError::CodecFailure};
    }

private:
    OpusEncoder *state_;
};
class Decoder final : public IAudioDecoder {
public:
    explicit Decoder(OpusDecoder *state) : state_(state) {}
    ~Decoder() override { opus_decoder_destroy(state_); }
    Result<std::size_t> decode(std::span<const std::uint8_t> payload, std::span<float> pcm) override {
        return run(payload, pcm, false);
    }
    Result<std::size_t> conceal(std::span<float> pcm) override { return run({}, pcm, false); }
    Result<std::size_t> recover(std::span<const std::uint8_t> next, std::span<float> pcm) override {
        return run(next, pcm, true);
    }
    void reset() noexcept override { static_cast<void>(opus_decoder_ctl(state_, OPUS_RESET_STATE)); }

private:
    Result<std::size_t> run(std::span<const std::uint8_t> payload, std::span<float> pcm, bool fec) {
        if (pcm.size() < kFrameSamples || payload.size() > 1275)
            return RtcError::InvalidArgument;
        // Reject a different duration before touching decoder history (bounded 20 ms output).
        if (!payload.empty() &&
            opus_packet_get_nb_samples(payload.data(), static_cast<opus_int32>(payload.size()), 48000) !=
                kFrameSamples)
            return RtcError::CodecFailure;
        const int result = opus_decode_float(state_, payload.empty() ? nullptr : payload.data(),
                                             static_cast<opus_int32>(payload.size()), pcm.data(),
                                             kFrameSamples, fec ? 1 : 0);
        if (result != kFrameSamples)
            return RtcError::CodecFailure;
        return static_cast<std::size_t>(result);
    }
    OpusDecoder *state_;
};
class Codec final : public IAudioCodec {
public:
    const AudioCodecInfo &info() const noexcept override { return info_; }
    Result<std::unique_ptr<IAudioEncoder>> createEncoder(const AudioEncoderConfig &config) override {
        if (config.sampleRate != 48000 || config.channels != 1 || config.frameDurationMs != 20)
            return RtcError::NotSupported;
        if (!std::isfinite(config.expectedPacketLoss) || config.expectedPacketLoss < 0 ||
            config.expectedPacketLoss > 1 || config.bitrateBps < 6000 || config.bitrateBps > 128000)
            return RtcError::InvalidArgument;
        int error = OPUS_OK;
        OpusEncoder *state = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &error);
        if (state == nullptr || error != OPUS_OK)
            return RtcError::CodecFailure;
        auto encoder = std::make_unique<Encoder>(state);
        if (!encoder->setBitrate(config.bitrateBps) ||
            !encoder->setExpectedPacketLoss(config.expectedPacketLoss) ||
            opus_encoder_ctl(state, OPUS_SET_INBAND_FEC(config.forwardErrorCorrection ? 1 : 0)) != OPUS_OK ||
            opus_encoder_ctl(state, OPUS_SET_DTX(config.discontinuousTransmission ? 1 : 0)) != OPUS_OK)
            return RtcError::CodecFailure;
        return std::unique_ptr<IAudioEncoder>{std::move(encoder)};
    }
    Result<std::unique_ptr<IAudioDecoder>> createDecoder(const AudioDecoderConfig &config) override {
        if (config.sampleRate != 48000 || config.channels != 1 || config.frameDurationMs != 20)
            return RtcError::NotSupported;
        int error = OPUS_OK;
        OpusDecoder *state = opus_decoder_create(48000, 1, &error);
        if (state == nullptr || error != OPUS_OK)
            return RtcError::CodecFailure;
        return std::unique_ptr<IAudioDecoder>{std::make_unique<Decoder>(state)};
    }

private:
    const AudioCodecInfo info_{"opus", 48000, 1, 20, 32000, 128000, true, true};
};
} // namespace
#endif
std::shared_ptr<IAudioCodec> createOpusCodec() {
#if CYRTC_HAVE_OPUS
    return std::make_shared<Codec>();
#else
    return {};
#endif
}
} // namespace cyrtc
