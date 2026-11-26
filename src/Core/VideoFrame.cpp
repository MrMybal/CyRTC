#include <CyRTC/Core/VideoFrame.hpp>

#include <algorithm>
#include <cstring>
#include <new>

namespace cyrtc {

namespace {

/// Rows start on 16-byte boundaries, which is what the SIMD paths of converters and codecs like.
constexpr int kStrideAlignment = 16;

[[nodiscard]] constexpr int alignUp(int value, int alignment) noexcept {
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace

Status VideoFrameBuffer::allocate(PixelFormat format, int width, int height) {
    constexpr int kMaxDimension = 16384;
    if (planeCount(format) == 0 || width <= 0 || height <= 0 || width > kMaxDimension || height > kMaxDimension) {
        return RtcError::InvalidArgument;
    }

    std::array<std::size_t, 3> offsets{};
    std::array<int, 3> strides{};
    std::size_t total = 0;
    for (int plane = 0; plane < planeCount(format); ++plane) {
        const auto index = static_cast<std::size_t>(plane);
        strides[index] = alignUp(planeRowBytes(format, plane, width), kStrideAlignment);
        offsets[index] = total;
        total += static_cast<std::size_t>(strides[index]) * static_cast<std::size_t>(planeRows(format, plane, height));
    }

    try {
        if (storage_.size() < total) {
            storage_.resize(total);
        }
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    }

    offsets_ = offsets;
    strides_ = strides;
    format_ = format;
    width_ = width;
    height_ = height;
    return {};
}

Status VideoFrameBuffer::copyFrom(const VideoFrameView &source) {
    if (!source.isValid()) {
        return RtcError::InvalidArgument;
    }
    if (const Status allocated = allocate(source.format, source.width, source.height); !allocated) {
        return allocated;
    }
    for (int plane = 0; plane < planeCount(format_); ++plane) {
        const auto index = static_cast<std::size_t>(plane);
        const auto rowBytes = static_cast<std::size_t>(planeRowBytes(format_, plane, width_));
        const int rows = planeRows(format_, plane, height_);
        const std::uint8_t *from = source.planes[index].data;
        std::uint8_t *to = storage_.data() + offsets_[index];
        for (int row = 0; row < rows; ++row) {
            std::memcpy(to, from, rowBytes);
            from += source.planes[index].stride;
            to += strides_[index];
        }
    }
    timestamp = source.timestamp;
    captureTime = source.captureTime;
    rotation = source.rotation;
    return {};
}

void VideoFrameBuffer::fillBlack() noexcept {
    if (empty()) {
        return;
    }
    const auto fillPlane = [this](int plane, std::uint8_t value) {
        const auto index = static_cast<std::size_t>(plane);
        std::memset(storage_.data() + offsets_[index], value,
                    static_cast<std::size_t>(strides_[index]) *
                        static_cast<std::size_t>(planeRows(format_, plane, height_)));
    };
    // Video-range black is Y = 16 with neutral chroma.
    const auto fillPattern = [this](std::array<std::uint8_t, 4> pattern) {
        std::uint8_t *row = storage_.data() + offsets_[0];
        for (int y = 0; y < height_; ++y) {
            for (int x = 0; x + 3 < strides_[0]; x += 4) {
                std::memcpy(row + x, pattern.data(), 4);
            }
            row += strides_[0];
        }
    };
    switch (format_) {
    case PixelFormat::I420:
        fillPlane(0, 16);
        fillPlane(1, 128);
        fillPlane(2, 128);
        break;
    case PixelFormat::NV12:
    case PixelFormat::NV21:
        fillPlane(0, 16);
        fillPlane(1, 128);
        break;
    case PixelFormat::YUY2:
        fillPattern({16, 128, 16, 128});
        break;
    case PixelFormat::UYVY:
        fillPattern({128, 16, 128, 16});
        break;
    case PixelFormat::RGBA:
    case PixelFormat::BGRA:
        fillPattern({0, 0, 0, 255});
        break;
    case PixelFormat::Unknown:
        break;
    }
}

std::uint8_t *VideoFrameBuffer::data(int plane) noexcept {
    if (plane < 0 || plane >= planeCount(format_)) {
        return nullptr;
    }
    return storage_.data() + offsets_[static_cast<std::size_t>(plane)];
}

const std::uint8_t *VideoFrameBuffer::data(int plane) const noexcept {
    if (plane < 0 || plane >= planeCount(format_)) {
        return nullptr;
    }
    return storage_.data() + offsets_[static_cast<std::size_t>(plane)];
}

int VideoFrameBuffer::stride(int plane) const noexcept {
    if (plane < 0 || plane >= planeCount(format_)) {
        return 0;
    }
    return strides_[static_cast<std::size_t>(plane)];
}

VideoFrameView VideoFrameBuffer::view() const noexcept {
    VideoFrameView result;
    result.format = format_;
    result.width = width_;
    result.height = height_;
    for (int plane = 0; plane < planeCount(format_); ++plane) {
        const auto index = static_cast<std::size_t>(plane);
        result.planes[index] = VideoPlane{storage_.data() + offsets_[index], strides_[index]};
    }
    result.timestamp = timestamp;
    result.captureTime = captureTime;
    result.rotation = rotation;
    return result;
}

} // namespace cyrtc
