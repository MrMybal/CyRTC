#pragma once

/// @file IVideoCodec.hpp
/// The contract of a video codec: a description, an encoder factory and a decoder factory.
///
/// CyRTC::Video provides OpenH264 (createOpenH264Codec()). An application plugs another codec (a
/// hardware encoder, AV1...) by implementing these three interfaces and listing the codec in
/// VideoPipelineConfig::codecs. Codecs consume and produce PixelFormat::I420 frames.

#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>
#include <CyRTC/Core/VideoFrame.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace cyrtc {

/// What a codec is and what it can do. Also the unit of video negotiation: two peers can exchange
/// video when they both list a codec with the same name.
struct VideoCodecInfo {
    /// Name used on the wire, lower case, for example "h264".
    std::string name;

    /// Largest picture the codec accepts, and highest frame rate.
    int maxWidth{1920};
    int maxHeight{1080};
    int maxFramesPerSecond{30};
};

/// What the pictures show. Encoders tune their tools and rate control differently for each.
enum class VideoContentHint : std::uint8_t {
    Camera = 0, ///< Natural video: favour motion.
    Screen,     ///< Screen sharing: favour sharp text, tolerate a low frame rate.
};

struct VideoEncoderConfig {
    int width{1280};
    int height{720};
    float framesPerSecond{30.0F};
    std::uint32_t bitrateBps{800'000};

    /// Distance between two periodic key frames, in frames. 0 sends a key frame only at the start
    /// and when one is requested, which is the right choice for a call: the receiver asks for one
    /// when it loses a packet.
    int keyFrameInterval{0};

    VideoContentHint content{VideoContentHint::Camera};

    /// Encoder threads. 0 lets the codec decide.
    int threads{0};
};

/// Outcome of IVideoEncoder::encode().
struct EncodedVideoInfo {
    /// The frame can be decoded without any previous frame (IDR).
    bool keyFrame{false};

    /// The rate control dropped the picture: nothing was written and nothing is to be sent.
    bool skipped{false};
};

/// Compresses pictures. One instance serves one outgoing stream.
///
/// Thread-safety: none. The owner calls every method from one thread at a time.
class IVideoEncoder {
public:
    virtual ~IVideoEncoder() = default;
    IVideoEncoder(const IVideoEncoder &) = delete;
    IVideoEncoder &operator=(const IVideoEncoder &) = delete;

    /// Encodes one I420 picture of the configured size.
    ///
    /// @param frame         The picture. Its timestamp orders the frames for the rate control.
    /// @param forceKeyFrame Produce a key frame now (start of stream, key frame request).
    /// @param output        Receives the whole access unit; previous content is discarded.
    /// @return what was produced, or InvalidArgument for a frame of another size or format,
    ///         or CodecFailure.
    [[nodiscard]] virtual Result<EncodedVideoInfo> encode(const VideoFrameView &frame, bool forceKeyFrame,
                                                          std::vector<std::uint8_t> &output) = 0;

    /// Changes the target bitrate and the frame rate the rate control assumes.
    virtual Status setRates(std::uint32_t bitrateBps, float framesPerSecond) = 0;

protected:
    IVideoEncoder() = default;
};

/// Decompresses pictures. One instance serves one incoming stream.
///
/// Thread-safety: none. The owner calls every method from one thread at a time.
class IVideoDecoder {
public:
    virtual ~IVideoDecoder() = default;
    IVideoDecoder(const IVideoDecoder &) = delete;
    IVideoDecoder &operator=(const IVideoDecoder &) = delete;

    /// Decodes one access unit.
    ///
    /// @param payload The bytes of one encoded frame, as produced by the matching encoder.
    /// @param picture On success with a picture: an I420 view of decoder-owned memory, valid until
    ///                the next call to decode() or reset(). The caller sets its timestamp.
    /// @return true when `picture` was filled, false when the decoder needs more data before it can
    ///         output a picture, or CodecFailure when the bitstream is unusable (the caller then
    ///         asks the sender for a key frame).
    [[nodiscard]] virtual Result<bool> decode(std::span<const std::uint8_t> payload,
                                              VideoFrameView &picture) = 0;

    /// Forgets the reference pictures. The next frame fed must be a key frame.
    virtual void reset() noexcept = 0;

protected:
    IVideoDecoder() = default;
};

/// A video codec: describes itself and creates encoders and decoders.
///
/// Thread-safety: info() and the two factories may be called concurrently from any thread.
class IVideoCodec {
public:
    virtual ~IVideoCodec() = default;
    IVideoCodec(const IVideoCodec &) = delete;
    IVideoCodec &operator=(const IVideoCodec &) = delete;

    [[nodiscard]] virtual const VideoCodecInfo &info() const noexcept = 0;

    /// @return an encoder, or NotSupported when the codec cannot work with this configuration,
    ///         or CodecFailure.
    [[nodiscard]] virtual Result<std::unique_ptr<IVideoEncoder>>
    createEncoder(const VideoEncoderConfig &config) = 0;

    [[nodiscard]] virtual Result<std::unique_ptr<IVideoDecoder>> createDecoder() = 0;

protected:
    IVideoCodec() = default;
};

} // namespace cyrtc
