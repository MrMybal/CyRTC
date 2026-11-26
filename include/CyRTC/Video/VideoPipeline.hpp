#pragma once

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/IVideoCodec.hpp>
#include <CyRTC/Core/JitterBuffer.hpp>
#include <CyRTC/Core/RtcSession.hpp>
#include <functional>
#include <memory>
#include <vector>

namespace cyrtc {
struct VideoPipelineConfig {
    /// Empty selects OpenH264 when available. No codec is silently substituted for H.264.
    std::vector<std::shared_ptr<IVideoCodec>> codecs;
    VideoEncoderConfig encoder{};
    VideoJitterConfig jitter{};
    PixelFormat outputFormat{PixelFormat::I420}; ///< I420 or RGBA.
    std::shared_ptr<MediaClock> clock{MediaClock::process()};
};
struct VideoPipelineCallbacks {
    /// Worker thread, serialized, outside internal locks. View valid until callback returns.
    /// May change callbacks or submit a frame; must not stop/destroy the pipeline from here.
    std::function<void(PeerId, VideoFrameView)> onRemoteVideoFrame;
    std::function<void(RtcError)> onError;
};
struct VideoPipelineStats {
    std::uint64_t framesSubmitted{0};
    std::uint64_t captureFramesDropped{0};
    std::uint64_t framesEncoded{0};
    std::uint64_t framesDecoded{0};
    std::uint64_t codecErrors{0};
};

/// Converts/encodes the newest capture frame and decodes/times each remote participant on a worker.
/// attach() precedes RtcSession::start(). Lifecycle/capture replacement are control-thread calls,
/// externally serialized; other operations and session handlers may run concurrently.
class VideoPipeline final : public IVideoSessionHandler, public std::enable_shared_from_this<VideoPipeline> {
public:
    [[nodiscard]] static Result<std::shared_ptr<VideoPipeline>> create(VideoPipelineConfig config = {});
    ~VideoPipeline() override;
    Status attach(const std::shared_ptr<RtcSession> &session);
    Status setCaptureSource(std::shared_ptr<IVideoCaptureSource> source);
    void setCallbacks(VideoPipelineCallbacks callbacks);
    Status start();
    void stop();
    [[nodiscard]] bool isRunning() const noexcept;
    /// Copies a borrowed frame; bounded latest-frame slot drops obsolete capture frames under load.
    Status submitFrame(const VideoFrameView &frame);
    void requestKeyFrame() noexcept;
    [[nodiscard]] VideoPipelineStats stats() const noexcept;

    std::vector<VideoCapability> videoCapabilities() override;
    void onVideoNegotiated(const std::shared_ptr<RtcSession> &, const VideoStreamParameters &) override;
    void onVideoFrame(const std::shared_ptr<RtcSession> &, const ReceivedVideoFrame &) override;
    void onKeyFrameRequested(const std::shared_ptr<RtcSession> &) override;
    void onTargetBitrateChanged(const std::shared_ptr<RtcSession> &, std::uint32_t) override;
    void onSessionClosed(const std::shared_ptr<RtcSession> &) override;

private:
    struct Impl;
    explicit VideoPipeline(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
} // namespace cyrtc
