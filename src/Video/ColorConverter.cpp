#include <CyRTC/Video/ColorConverter.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#if CYRTC_HAVE_LIBYUV
#    include <libyuv.h>
#endif

namespace cyrtc {
namespace {
std::uint8_t byte(int value) {
    return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}
std::array<int, 3> yuvAt(const VideoFrameView &s, int x, int y) {
    const auto *row = s.planes[0].data + static_cast<std::ptrdiff_t>(y) * s.planes[0].stride;
    switch (s.format) {
    case PixelFormat::I420:
        return {row[x], s.planes[1].data[static_cast<std::ptrdiff_t>(y / 2) * s.planes[1].stride + x / 2],
                s.planes[2].data[static_cast<std::ptrdiff_t>(y / 2) * s.planes[2].stride + x / 2]};
    case PixelFormat::NV12:
    case PixelFormat::NV21: {
        const auto *uv =
            s.planes[1].data + static_cast<std::ptrdiff_t>(y / 2) * s.planes[1].stride + (x / 2) * 2;
        return {row[x], uv[s.format == PixelFormat::NV12 ? 0 : 1], uv[s.format == PixelFormat::NV12 ? 1 : 0]};
    }
    case PixelFormat::YUY2:
        return {row[(x / 2) * 4 + (x % 2) * 2], row[(x / 2) * 4 + 1], row[(x / 2) * 4 + 3]};
    case PixelFormat::UYVY:
        return {row[(x / 2) * 4 + (x % 2) * 2 + 1], row[(x / 2) * 4], row[(x / 2) * 4 + 2]};
    case PixelFormat::RGBA:
    case PixelFormat::BGRA: {
        const int r = row[x * 4 + (s.format == PixelFormat::RGBA ? 0 : 2)];
        const int g = row[x * 4 + 1];
        const int b = row[x * 4 + (s.format == PixelFormat::RGBA ? 2 : 0)];
        return {((66 * r + 129 * g + 25 * b + 128) >> 8) + 16,
                ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128,
                ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128};
    }
    default:
        return {16, 128, 128};
    }
}
void copyMetadata(const VideoFrameView &source, VideoFrameBuffer &target) {
    target.timestamp = source.timestamp;
    target.captureTime = source.captureTime;
    target.rotation = source.rotation;
}
} // namespace
struct ColorConverter::Impl {
    VideoFrameBuffer intermediate;
};
ColorConverter::ColorConverter() : impl_(std::make_unique<Impl>()) {}
ColorConverter::~ColorConverter() = default;
bool ColorConverter::hasLibyuv() noexcept {
    return CYRTC_HAVE_LIBYUV != 0;
}
Status ColorConverter::toI420(const VideoFrameView &source, VideoFrameBuffer &destination, int width,
                              int height) {
    if (!source.isValid() || planeCount(source.format) == 0)
        return RtcError::InvalidArgument;
    if (width == 0)
        width = source.width;
    if (height == 0)
        height = source.height;
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384)
        return RtcError::InvalidArgument;
    auto &temp = impl_->intermediate;
    if (const auto status = temp.allocate(PixelFormat::I420, source.width, source.height); !status)
        return status;
#if CYRTC_HAVE_LIBYUV
    const auto &p = source.planes;
    int result = -1;
    switch (source.format) {
    case PixelFormat::I420:
        result = libyuv::I420Copy(p[0].data, p[0].stride, p[1].data, p[1].stride, p[2].data, p[2].stride,
                                  temp.data(0), temp.stride(0), temp.data(1), temp.stride(1), temp.data(2),
                                  temp.stride(2), source.width, source.height);
        break;
    case PixelFormat::NV12:
        result = libyuv::NV12ToI420(p[0].data, p[0].stride, p[1].data, p[1].stride, temp.data(0),
                                    temp.stride(0), temp.data(1), temp.stride(1), temp.data(2),
                                    temp.stride(2), source.width, source.height);
        break;
    case PixelFormat::NV21:
        result = libyuv::NV21ToI420(p[0].data, p[0].stride, p[1].data, p[1].stride, temp.data(0),
                                    temp.stride(0), temp.data(1), temp.stride(1), temp.data(2),
                                    temp.stride(2), source.width, source.height);
        break;
    case PixelFormat::RGBA:
        result =
            libyuv::ABGRToI420(p[0].data, p[0].stride, temp.data(0), temp.stride(0), temp.data(1),
                               temp.stride(1), temp.data(2), temp.stride(2), source.width, source.height);
        break;
    case PixelFormat::BGRA:
        result =
            libyuv::ARGBToI420(p[0].data, p[0].stride, temp.data(0), temp.stride(0), temp.data(1),
                               temp.stride(1), temp.data(2), temp.stride(2), source.width, source.height);
        break;
    case PixelFormat::YUY2:
        result =
            libyuv::YUY2ToI420(p[0].data, p[0].stride, temp.data(0), temp.stride(0), temp.data(1),
                               temp.stride(1), temp.data(2), temp.stride(2), source.width, source.height);
        break;
    case PixelFormat::UYVY:
        result =
            libyuv::UYVYToI420(p[0].data, p[0].stride, temp.data(0), temp.stride(0), temp.data(1),
                               temp.stride(1), temp.data(2), temp.stride(2), source.width, source.height);
        break;
    default:
        break;
    }
    if (result != 0)
        return RtcError::InvalidArgument;
#else
    for (int y = 0; y < source.height; ++y)
        for (int x = 0; x < source.width; ++x)
            temp.data(0)[static_cast<std::ptrdiff_t>(y) * temp.stride(0) + x] = byte(yuvAt(source, x, y)[0]);
    for (int y = 0; y < source.height; y += 2) {
        for (int x = 0; x < source.width; x += 2) {
            int u = 0, v = 0, n = 0;
            for (int dy = 0; dy < 2 && y + dy < source.height; ++dy)
                for (int dx = 0; dx < 2 && x + dx < source.width; ++dx) {
                    const auto value = yuvAt(source, x + dx, y + dy);
                    u += value[1];
                    v += value[2];
                    ++n;
                }
            temp.data(1)[static_cast<std::ptrdiff_t>(y / 2) * temp.stride(1) + x / 2] = byte(u / n);
            temp.data(2)[static_cast<std::ptrdiff_t>(y / 2) * temp.stride(2) + x / 2] = byte(v / n);
        }
    }
#endif
    if (const auto status = destination.allocate(PixelFormat::I420, width, height); !status)
        return status;
#if CYRTC_HAVE_LIBYUV
    if (libyuv::I420Scale(temp.data(0), temp.stride(0), temp.data(1), temp.stride(1), temp.data(2),
                          temp.stride(2), temp.width(), temp.height(), destination.data(0),
                          destination.stride(0), destination.data(1), destination.stride(1),
                          destination.data(2), destination.stride(2), width, height,
                          libyuv::kFilterBilinear) != 0)
        return RtcError::InvalidArgument;
#else
    for (int p = 0; p < 3; ++p) {
        const int outW = planeRowBytes(PixelFormat::I420, p, width),
                  outH = planeRows(PixelFormat::I420, p, height);
        const int inW = planeRowBytes(PixelFormat::I420, p, temp.width()),
                  inH = planeRows(PixelFormat::I420, p, temp.height());
        for (int y = 0; y < outH; ++y)
            for (int x = 0; x < outW; ++x)
                destination.data(p)[static_cast<std::ptrdiff_t>(y) * destination.stride(p) + x] = temp.data(
                    p)[static_cast<std::ptrdiff_t>(y * inH / outH) * temp.stride(p) + x * inW / outW];
    }
#endif
    copyMetadata(source, destination);
    return {};
}
Status ColorConverter::toRGBA(const VideoFrameView &source, VideoFrameBuffer &destination) {
    if (!source.isValid() || planeCount(source.format) == 0)
        return RtcError::InvalidArgument;
    // Preserve the input before destination.allocate() in case the caller converts in place.
    VideoFrameBuffer input;
    if (const auto status = input.copyFrom(source); !status)
        return status;
    const auto view = input.view();
    if (const auto status = destination.allocate(PixelFormat::RGBA, view.width, view.height); !status)
        return status;
#if CYRTC_HAVE_LIBYUV
    if (view.format == PixelFormat::I420) {
        if (libyuv::I420ToABGR(view.planes[0].data, view.planes[0].stride, view.planes[1].data,
                               view.planes[1].stride, view.planes[2].data, view.planes[2].stride,
                               destination.data(0), destination.stride(0), view.width, view.height) != 0)
            return RtcError::InvalidArgument;
        copyMetadata(view, destination);
        return {};
    }
#endif
    for (int y = 0; y < view.height; ++y) {
        auto *row = destination.data(0) + static_cast<std::ptrdiff_t>(y) * destination.stride(0);
        for (int x = 0; x < view.width; ++x) {
            if (view.format == PixelFormat::RGBA || view.format == PixelFormat::BGRA) {
                const auto *pixel =
                    view.planes[0].data + static_cast<std::ptrdiff_t>(y) * view.planes[0].stride + x * 4;
                row[x * 4] = pixel[view.format == PixelFormat::RGBA ? 0 : 2];
                row[x * 4 + 1] = pixel[1];
                row[x * 4 + 2] = pixel[view.format == PixelFormat::RGBA ? 2 : 0];
                row[x * 4 + 3] = pixel[3];
            } else {
                const auto value = yuvAt(view, x, y);
                const int c = value[0] - 16, d = value[1] - 128, e = value[2] - 128;
                row[x * 4] = byte((298 * c + 409 * e + 128) >> 8);
                row[x * 4 + 1] = byte((298 * c - 100 * d - 208 * e + 128) >> 8);
                row[x * 4 + 2] = byte((298 * c + 516 * d + 128) >> 8);
                row[x * 4 + 3] = 255;
            }
        }
    }
    copyMetadata(view, destination);
    return {};
}
} // namespace cyrtc
