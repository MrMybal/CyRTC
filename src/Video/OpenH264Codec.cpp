#include <CyRTC/Video/OpenH264Codec.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#if CYRTC_HAVE_OPENH264
#    include <wels/codec_api.h>
#endif

namespace cyrtc {
bool isOpenH264Available() noexcept {
    return CYRTC_HAVE_OPENH264 != 0;
}
#if CYRTC_HAVE_OPENH264
namespace {
class Encoder final : public IVideoEncoder {
public:
    Encoder(ISVCEncoder *encoder, VideoEncoderConfig config) : state_(encoder), config_(config) {}
    ~Encoder() override {
        state_->Uninitialize();
        WelsDestroySVCEncoder(state_);
    }
    Result<EncodedVideoInfo> encode(const VideoFrameView &frame, bool force,
                                    std::vector<std::uint8_t> &output) override {
        output.clear();
        if (!frame.isValid() || frame.format != PixelFormat::I420 || frame.width != config_.width ||
            frame.height != config_.height)
            return RtcError::InvalidArgument;
        if (force && state_->ForceIntraFrame(true) != cmResultSuccess)
            return RtcError::CodecFailure;
        SSourcePicture picture{};
        picture.iColorFormat = videoFormatI420;
        picture.iPicWidth = frame.width;
        picture.iPicHeight = frame.height;
        picture.uiTimeStamp = static_cast<long long>(ticksToMicros(frame.timestamp) / 1000);
        for (std::size_t p = 0; p < 3; ++p) {
            picture.pData[p] = const_cast<unsigned char *>(frame.planes[p].data);
            picture.iStride[p] = frame.planes[p].stride;
        }
        SFrameBSInfo info{};
        if (state_->EncodeFrame(&picture, &info) != cmResultSuccess)
            return RtcError::CodecFailure;
        if (info.eFrameType == videoFrameTypeSkip)
            return EncodedVideoInfo{false, true};
        for (int layer = 0; layer < info.iLayerNum; ++layer) {
            const auto &data = info.sLayerInfo[layer];
            std::size_t size = 0;
            for (int nal = 0; nal < data.iNalCount; ++nal)
                size += static_cast<std::size_t>(data.pNalLengthInByte[nal]);
            output.insert(output.end(), data.pBsBuf, data.pBsBuf + size);
        }
        return EncodedVideoInfo{info.eFrameType == videoFrameTypeIDR, output.empty()};
    }
    Status setRates(std::uint32_t bitrate, float fps) override {
        if (bitrate == 0 || bitrate > 100'000'000 || !std::isfinite(fps) || fps <= 0 || fps > 120)
            return RtcError::InvalidArgument;
        SBitrateInfo rate{};
        rate.iLayer = SPATIAL_LAYER_ALL;
        rate.iBitrate = static_cast<int>(bitrate);
        if (state_->SetOption(ENCODER_OPTION_BITRATE, &rate) != cmResultSuccess ||
            state_->SetOption(ENCODER_OPTION_FRAME_RATE, &fps) != cmResultSuccess)
            return RtcError::CodecFailure;
        return {};
    }

private:
    ISVCEncoder *state_;
    VideoEncoderConfig config_;
};
class Decoder final : public IVideoDecoder {
public:
    explicit Decoder(ISVCDecoder *decoder) : state_(decoder) {}
    ~Decoder() override {
        state_->Uninitialize();
        WelsDestroyDecoder(state_);
    }
    Result<bool> decode(std::span<const std::uint8_t> payload, VideoFrameView &picture) override {
        if (payload.empty() || payload.size() > 16 * 1024 * 1024)
            return RtcError::InvalidArgument;
        unsigned char *planes[3]{};
        SBufferInfo info{};
        const auto result =
            state_->DecodeFrameNoDelay(payload.data(), static_cast<int>(payload.size()), planes, &info);
        if (result != dsErrorFree)
            return RtcError::CodecFailure;
        if (info.iBufferStatus != 1)
            return false;
        picture = {};
        picture.format = PixelFormat::I420;
        picture.width = info.UsrData.sSystemBuffer.iWidth;
        picture.height = info.UsrData.sSystemBuffer.iHeight;
        for (std::size_t p = 0; p < 3; ++p)
            picture.planes[p] = {planes[p], info.UsrData.sSystemBuffer.iStride[p == 0 ? 0 : 1]};
        return picture.isValid();
    }
    void reset() noexcept override {
        state_->Uninitialize();
        SDecodingParam parameters{};
        parameters.eEcActiveIdc = ERROR_CON_DISABLE;
        parameters.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
        static_cast<void>(state_->Initialize(&parameters));
    }

private:
    ISVCDecoder *state_;
};
class Codec final : public IVideoCodec {
public:
    const VideoCodecInfo &info() const noexcept override { return info_; }
    Result<std::unique_ptr<IVideoEncoder>> createEncoder(const VideoEncoderConfig &config) override {
        if (config.width < 16 || config.height < 16 || config.width > info_.maxWidth ||
            config.height > info_.maxHeight || config.width % 2 || config.height % 2 ||
            !std::isfinite(config.framesPerSecond) || config.framesPerSecond <= 0 ||
            config.framesPerSecond > 60 || config.bitrateBps == 0 || config.bitrateBps > 100'000'000 ||
            config.keyFrameInterval < 0 || config.threads < 0 || config.threads > 16)
            return RtcError::InvalidArgument;
        ISVCEncoder *state = nullptr;
        if (WelsCreateSVCEncoder(&state) != 0 || !state)
            return RtcError::CodecFailure;
        auto encoder = std::make_unique<Encoder>(state, config);
        SEncParamExt parameters{};
        if (state->GetDefaultParams(&parameters) != cmResultSuccess)
            return RtcError::CodecFailure;
        parameters.iUsageType =
            config.content == VideoContentHint::Screen ? SCREEN_CONTENT_REAL_TIME : CAMERA_VIDEO_REAL_TIME;
        parameters.iPicWidth = config.width;
        parameters.iPicHeight = config.height;
        parameters.iTargetBitrate = static_cast<int>(config.bitrateBps);
        parameters.iRCMode = RC_BITRATE_MODE;
        parameters.fMaxFrameRate = config.framesPerSecond;
        parameters.iTemporalLayerNum = 1;
        parameters.iSpatialLayerNum = 1;
        parameters.uiIntraPeriod = static_cast<unsigned int>(config.keyFrameInterval);
        parameters.iMultipleThreadIdc = static_cast<unsigned short>(config.threads);
        auto &layer = parameters.sSpatialLayers[0];
        layer.iVideoWidth = config.width;
        layer.iVideoHeight = config.height;
        layer.fFrameRate = config.framesPerSecond;
        layer.iSpatialBitrate = static_cast<int>(config.bitrateBps);
        layer.iMaxSpatialBitrate = static_cast<int>(config.bitrateBps);
        if (state->InitializeExt(&parameters) != cmResultSuccess)
            return RtcError::CodecFailure;
        return std::unique_ptr<IVideoEncoder>{std::move(encoder)};
    }
    Result<std::unique_ptr<IVideoDecoder>> createDecoder() override {
        ISVCDecoder *state = nullptr;
        if (WelsCreateDecoder(&state) != 0 || !state)
            return RtcError::CodecFailure;
        auto decoder = std::make_unique<Decoder>(state);
        SDecodingParam parameters{};
        parameters.eEcActiveIdc = ERROR_CON_DISABLE;
        parameters.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
        if (state->Initialize(&parameters) != cmResultSuccess)
            return RtcError::CodecFailure;
        return std::unique_ptr<IVideoDecoder>{std::move(decoder)};
    }

private:
    const VideoCodecInfo info_{"h264", 3840, 2160, 60};
};
} // namespace
#endif
std::shared_ptr<IVideoCodec> createOpenH264Codec() {
#if CYRTC_HAVE_OPENH264
    return std::make_shared<Codec>();
#else
    return {};
#endif
}
} // namespace cyrtc
