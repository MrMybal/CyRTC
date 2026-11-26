#pragma once

/// @file VideoFrame.hpp
/// Raw video frames: a non-owning view (VideoFrameView) and an owning buffer (VideoFrameBuffer).
///
/// CyRTC has no rendering code. Decoded frames reach the application as a VideoFrameView through a
/// callback, and the application uploads the planes to whatever it draws with (OpenGL, Vulkan,
/// Direct3D, Metal, Dear ImGui, Qt...).

#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace cyrtc {

/// Memory layout of a frame. The names describe the byte order in memory, whatever the endianness.
enum class PixelFormat : std::uint8_t {
    Unknown = 0,
    I420, ///< Planar YUV 4:2:0, three planes: Y, U, V. The format codecs work with.
    NV12, ///< Semi-planar YUV 4:2:0, two planes: Y, then interleaved U,V.
    NV21, ///< Semi-planar YUV 4:2:0, two planes: Y, then interleaved V,U.
    YUY2, ///< Packed YUV 4:2:2, one plane: Y0 U Y1 V.
    UYVY, ///< Packed YUV 4:2:2, one plane: U Y0 V Y1.
    RGBA, ///< Packed, one plane, bytes R, G, B, A.
    BGRA, ///< Packed, one plane, bytes B, G, R, A.
};

[[nodiscard]] constexpr std::string_view toString(PixelFormat format) noexcept {
    switch (format) {
    case PixelFormat::Unknown:
        return "Unknown";
    case PixelFormat::I420:
        return "I420";
    case PixelFormat::NV12:
        return "NV12";
    case PixelFormat::NV21:
        return "NV21";
    case PixelFormat::YUY2:
        return "YUY2";
    case PixelFormat::UYVY:
        return "UYVY";
    case PixelFormat::RGBA:
        return "RGBA";
    case PixelFormat::BGRA:
        return "BGRA";
    }
    return "Invalid";
}

/// Number of planes of a format: 3, 2, 1, or 0 for Unknown.
[[nodiscard]] constexpr int planeCount(PixelFormat format) noexcept {
    switch (format) {
    case PixelFormat::I420:
        return 3;
    case PixelFormat::NV12:
    case PixelFormat::NV21:
        return 2;
    case PixelFormat::YUY2:
    case PixelFormat::UYVY:
    case PixelFormat::RGBA:
    case PixelFormat::BGRA:
        return 1;
    case PixelFormat::Unknown:
        break;
    }
    return 0;
}

/// Number of rows of plane `plane` in a frame `height` rows tall.
[[nodiscard]] constexpr int planeRows(PixelFormat format, int plane, int height) noexcept {
    const bool chroma420 = plane > 0 && (format == PixelFormat::I420 || format == PixelFormat::NV12 ||
                                         format == PixelFormat::NV21);
    return chroma420 ? (height + 1) / 2 : height;
}

/// Minimum number of bytes one row of plane `plane` occupies in a frame `width` pixels wide.
[[nodiscard]] constexpr int planeRowBytes(PixelFormat format, int plane, int width) noexcept {
    switch (format) {
    case PixelFormat::I420:
        return plane == 0 ? width : (width + 1) / 2;
    case PixelFormat::NV12:
    case PixelFormat::NV21:
        return plane == 0 ? width : ((width + 1) / 2) * 2;
    case PixelFormat::YUY2:
    case PixelFormat::UYVY:
        return ((width + 1) / 2) * 4;
    case PixelFormat::RGBA:
    case PixelFormat::BGRA:
        return width * 4;
    case PixelFormat::Unknown:
        break;
    }
    return 0;
}

/// Clockwise rotation to apply to a frame before it is displayed upright. Capture sources report it
/// (phone cameras); CyRTC carries frames unrotated.
enum class VideoRotation : std::uint16_t {
    None = 0,
    Cw90 = 90,
    Cw180 = 180,
    Cw270 = 270,
};

/// One plane of a frame: `stride` bytes separate the start of two consecutive rows.
struct VideoPlane {
    const std::uint8_t *data{nullptr};
    int stride{0};
};

/// A non-owning view of one video frame.
///
/// The planes belong to whoever produced the view (a capture source, a decoder, a
/// VideoFrameBuffer) and are valid for the duration documented by that producer: usually until the
/// callback that received the view returns. Copy the pixels (VideoFrameBuffer::copyFrom) to keep
/// them longer.
struct VideoFrameView {
    PixelFormat format{PixelFormat::Unknown};
    int width{0};
    int height{0};
    std::array<VideoPlane, 3> planes{};

    /// Position of the frame on its sender's media timeline. Set by the video pipeline; a capture
    /// source leaves it at 0.
    MediaTicks timestamp{0};

    /// When the frame was captured, on the local monotonic clock. A capture source that knows it
    /// sets it; a default-constructed value means "now".
    TimePoint captureTime{};

    VideoRotation rotation{VideoRotation::None};

    /// True when the format is known, the dimensions are positive and every plane the format needs
    /// has a pointer and a stride wide enough for one row.
    [[nodiscard]] constexpr bool isValid() const noexcept {
        if (planeCount(format) == 0 || width <= 0 || height <= 0 || width > 16384 || height > 16384) {
            return false;
        }
        for (int plane = 0; plane < planeCount(format); ++plane) {
            const VideoPlane &p = planes[static_cast<std::size_t>(plane)];
            if (p.data == nullptr || p.stride < planeRowBytes(format, plane, width)) {
                return false;
            }
        }
        return true;
    }
};

/// An owning video frame with contiguous storage.
///
/// allocate() keeps the existing storage when it is large enough, so a buffer reused for frames of
/// the same size allocates once. Not thread-safe.
class VideoFrameBuffer {
public:
    VideoFrameBuffer() = default;

    /// Sizes the buffer for a frame. The pixels are left uninitialized.
    /// @return success, or InvalidArgument for an unknown format or non-positive dimensions,
    ///         or OutOfMemory.
    Status allocate(PixelFormat format, int width, int height);

    /// Sizes the buffer like `source` and copies its pixels, timestamps and rotation.
    Status copyFrom(const VideoFrameView &source);

    /// Fills an I420, NV12 or NV21 buffer with black, a packed YUV buffer with black, an RGB buffer
    /// with opaque black.
    void fillBlack() noexcept;

    [[nodiscard]] PixelFormat format() const noexcept { return format_; }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] bool empty() const noexcept { return format_ == PixelFormat::Unknown; }

    /// Writable pointer to the first row of a plane, or nullptr when the plane does not exist.
    [[nodiscard]] std::uint8_t *data(int plane) noexcept;
    [[nodiscard]] const std::uint8_t *data(int plane) const noexcept;
    [[nodiscard]] int stride(int plane) const noexcept;

    /// A view of the whole frame, valid until the buffer is reallocated or destroyed.
    [[nodiscard]] VideoFrameView view() const noexcept;

    MediaTicks timestamp{0};
    TimePoint captureTime{};
    VideoRotation rotation{VideoRotation::None};

private:
    std::vector<std::uint8_t> storage_;
    std::array<std::size_t, 3> offsets_{};
    std::array<int, 3> strides_{};
    PixelFormat format_{PixelFormat::Unknown};
    int width_{0};
    int height_{0};
};

} // namespace cyrtc
