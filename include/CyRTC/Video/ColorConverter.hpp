#pragma once

#include <CyRTC/Core/VideoFrame.hpp>
#include <memory>

namespace cyrtc {
/// Converts capture formats to codec I420 and decoded I420 to display RGBA. libyuv accelerates
/// conversion/scaling when linked; a portable BT.601 limited-range implementation is always usable.
/// A converter is reusable but requires one owner thread. Output buffers own all their pixels.
class ColorConverter {
public:
    ColorConverter();
    ~ColorConverter();
    ColorConverter(const ColorConverter &) = delete;
    ColorConverter &operator=(const ColorConverter &) = delete;
    Status toI420(const VideoFrameView &source, VideoFrameBuffer &destination, int width = 0, int height = 0);
    Status toRGBA(const VideoFrameView &source, VideoFrameBuffer &destination);
    [[nodiscard]] static bool hasLibyuv() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace cyrtc
