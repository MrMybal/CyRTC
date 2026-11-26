#include "TestSupport.hpp"
#include <CyRTC/Video/ColorConverter.hpp>
#include <CyRTC/Video/OpenH264Codec.hpp>
#include <CyRTC/Video/Capture.hpp>
#include <array>

using namespace cyrtc;
CYRTC_TEST(capture_factories_link_without_opening_any_device) {
    CYRTC_CHECK(!isCaptureSupported(static_cast<CaptureKind>(255)));
    CYRTC_CHECK(androidCaptureSurface({}) == nullptr);
    ScreenCaptureOptions options;
    options.kind = CaptureKind::Camera;
    CYRTC_CHECK(createScreenCaptureSource(options).error() == RtcError::InvalidArgument);
}
CYRTC_TEST(converter_preserves_rgba_byte_order_and_odd_chroma_dimensions) {
    ColorConverter converter;
    VideoFrameBuffer rgb, yuv, restored;
    CYRTC_REQUIRE(rgb.allocate(PixelFormat::RGBA, 17, 15));
    for (int y = 0; y < 15; ++y)
        for (int x = 0; x < 17; ++x) {
            auto *p = rgb.data(0) + y * rgb.stride(0) + x * 4;
            p[0] = 255;
            p[1] = 0;
            p[2] = 0;
            p[3] = 255;
        }
    CYRTC_REQUIRE(converter.toI420(rgb.view(), yuv));
    CYRTC_CHECK(yuv.stride(1) >= 9 && planeRowBytes(PixelFormat::I420, 1, yuv.width()) == 9);
    CYRTC_REQUIRE(converter.toRGBA(yuv.view(), restored));
    CYRTC_CHECK(restored.data(0)[0] > 240 && restored.data(0)[2] < 15);
    CYRTC_REQUIRE(converter.toI420(yuv.view(), yuv, 32, 24));
    CYRTC_CHECK(yuv.width() == 32 && yuv.height() == 24);
}
CYRTC_TEST(openh264_roundtrip_and_requested_idr_when_available) {
    auto codec = createOpenH264Codec();
    CYRTC_CHECK(static_cast<bool>(codec) == isOpenH264Available());
    if (!codec)
        return;
    VideoEncoderConfig config;
    config.width = 64;
    config.height = 48;
    config.bitrateBps = 250000;
    auto encoder = codec->createEncoder(config);
    auto decoder = codec->createDecoder();
    CYRTC_REQUIRE(encoder && decoder);
    VideoFrameBuffer frame;
    CYRTC_REQUIRE(frame.allocate(PixelFormat::I420, 64, 48));
    frame.fillBlack();
    std::vector<std::uint8_t> payload;
    auto encoded = (*encoder)->encode(frame.view(), true, payload);
    CYRTC_REQUIRE(encoded && encoded->keyFrame && !payload.empty());
    VideoFrameView decoded;
    auto result = (*decoder)->decode(payload, decoded);
    CYRTC_REQUIRE(result && *result);
    CYRTC_CHECK(decoded.isValid() && decoded.width == 64 && decoded.height == 48);
    CYRTC_CHECK((*encoder)->setRates(180000, 25));
}
