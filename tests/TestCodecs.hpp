#pragma once
#include <CyRTC/Core/IVideoCodec.hpp>
#include <algorithm>

namespace cyrtctest {
/// Lossless, deliberately large I420 access units. Test-only wire name prevents production peers
/// from confusing this fixture with H.264, and exercises fragmentation on every frame.
class RawVideoCodec final : public cyrtc::IVideoCodec {
    class Encoder final : public cyrtc::IVideoEncoder {
    public:
        cyrtc::Result<cyrtc::EncodedVideoInfo> encode(const cyrtc::VideoFrameView &frame, bool key,
                                                      std::vector<std::uint8_t> &out) override {
            if (!frame.isValid() || frame.format != cyrtc::PixelFormat::I420)
                return cyrtc::RtcError::InvalidArgument;
            out = {static_cast<std::uint8_t>(frame.width >> 8), static_cast<std::uint8_t>(frame.width),
                   static_cast<std::uint8_t>(frame.height >> 8), static_cast<std::uint8_t>(frame.height)};
            for (int p = 0; p < 3; ++p)
                for (int y = 0; y < cyrtc::planeRows(frame.format, p, frame.height); ++y) {
                    const auto *row =
                        frame.planes[static_cast<std::size_t>(p)].data +
                        static_cast<std::ptrdiff_t>(y) * frame.planes[static_cast<std::size_t>(p)].stride;
                    out.insert(out.end(), row, row + cyrtc::planeRowBytes(frame.format, p, frame.width));
                }
            return cyrtc::EncodedVideoInfo{key, false};
        }
        cyrtc::Status setRates(std::uint32_t, float) override { return {}; }
    };
    class Decoder final : public cyrtc::IVideoDecoder {
    public:
        cyrtc::Result<bool> decode(std::span<const std::uint8_t> payload,
                                   cyrtc::VideoFrameView &view) override {
            if (payload.size() < 4)
                return cyrtc::RtcError::CodecFailure;
            const int width = (payload[0] << 8) | payload[1], height = (payload[2] << 8) | payload[3];
            const auto status = buffer_.allocate(cyrtc::PixelFormat::I420, width, height);
            if (!status)
                return status.error();
            std::size_t offset = 4;
            for (int p = 0; p < 3; ++p) {
                const auto size = static_cast<std::size_t>(buffer_.stride(p)) *
                                  static_cast<std::size_t>(cyrtc::planeRows(buffer_.format(), p, height));
                if (size > payload.size() - offset)
                    return cyrtc::RtcError::CodecFailure;
                std::copy_n(payload.data() + offset, size, buffer_.data(p));
                offset += size;
            }
            if (offset != payload.size())
                return cyrtc::RtcError::CodecFailure;
            view = buffer_.view();
            return true;
        }
        void reset() noexcept override {}

    private:
        cyrtc::VideoFrameBuffer buffer_;
    };

public:
    const cyrtc::VideoCodecInfo &info() const noexcept override { return info_; }
    cyrtc::Result<std::unique_ptr<cyrtc::IVideoEncoder>>
    createEncoder(const cyrtc::VideoEncoderConfig &) override {
        return std::unique_ptr<cyrtc::IVideoEncoder>{std::make_unique<Encoder>()};
    }
    cyrtc::Result<std::unique_ptr<cyrtc::IVideoDecoder>> createDecoder() override {
        return std::unique_ptr<cyrtc::IVideoDecoder>{std::make_unique<Decoder>()};
    }

private:
    const cyrtc::VideoCodecInfo info_{"test-i420", 640, 480, 60};
};
} // namespace cyrtctest
