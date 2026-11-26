#include <CyRTC/Video/VideoPipeline.hpp>
#include <CyRTC/Video/ColorConverter.hpp>
#include <CyRTC/Video/OpenH264Codec.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <system_error>
#include <utility>

namespace cyrtc {
struct VideoPipeline::Impl {
    explicit Impl(VideoPipelineConfig configIn) : config(std::move(configIn)) {}
    struct Endpoint {
        std::weak_ptr<RtcSession> session;
        std::mutex mutex;
        VideoJitterBuffer jitter;
        VideoStreamParameters parameters;
        std::shared_ptr<IVideoCodec> codec;
        // Encoder/decoder and their storage belong exclusively to the worker.
        std::unique_ptr<IVideoEncoder> encoder;
        std::unique_ptr<IVideoDecoder> decoder;
        VideoEncoderConfig encoderConfig;
        bool initializationFailed{false};
        ColorConverter converter;
        VideoFrameBuffer converted, displayed;
        std::vector<std::uint8_t> payload;
        std::atomic<bool> forceKeyFrame{true};
        std::atomic<std::uint32_t> bitrate{0};
        std::uint32_t appliedBitrate{0};
        TimePoint lastSent{}, lastRequest{};
    };
    VideoPipelineConfig config;
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::shared_ptr<Endpoint>> endpoints;
    std::optional<VideoFrameBuffer> pending;
    std::shared_ptr<IVideoCaptureSource> source;
    std::shared_ptr<const VideoPipelineCallbacks> callbacks;
    std::atomic<bool> running{false};
    std::atomic<RtcError> captureError{RtcError::None};
    std::atomic<std::uint64_t> submitted{0}, dropped{0}, encoded{0}, decoded{0}, errors{0};
    std::thread worker;
    std::shared_ptr<Endpoint> find(const std::shared_ptr<RtcSession> &session) {
        const std::lock_guard lock(mutex);
        for (const auto &endpoint : endpoints)
            if (endpoint->session.lock() == session)
                return endpoint;
        return {};
    }
    void report(RtcError reason) {
        std::shared_ptr<const VideoPipelineCallbacks> handler;
        {
            const std::lock_guard lock(mutex);
            handler = callbacks;
        }
        if (handler && handler->onError)
            handler->onError(reason);
    }
    bool initialize(Endpoint &endpoint) {
        if (endpoint.encoder && endpoint.decoder)
            return true;
        std::shared_ptr<IVideoCodec> codec;
        VideoStreamParameters parameters;
        {
            const std::lock_guard lock(endpoint.mutex);
            codec = endpoint.codec;
            parameters = endpoint.parameters;
        }
        if (!codec || endpoint.initializationFailed)
            return false;
        auto &settings = endpoint.encoderConfig;
        settings = config.encoder;
        settings.width = std::min(settings.width, static_cast<int>(parameters.maxWidth)) & ~1;
        settings.height = std::min(settings.height, static_cast<int>(parameters.maxHeight)) & ~1;
        settings.framesPerSecond =
            std::min(settings.framesPerSecond, static_cast<float>(parameters.maxFramesPerSecond));
        settings.bitrateBps = std::min(settings.bitrateBps, parameters.maxBitrateBps);
        auto encoder = codec->createEncoder(settings);
        auto decoder = codec->createDecoder();
        if (!encoder || !decoder) {
            endpoint.initializationFailed = true;
            ++errors;
            report(RtcError::CodecFailure);
            return false;
        }
        endpoint.encoder = std::move(encoder).value();
        endpoint.decoder = std::move(decoder).value();
        return true;
    }
    void run() {
        while (running.load(std::memory_order_acquire)) {
            if (const auto reason = captureError.exchange(RtcError::None); reason != RtcError::None)
                report(reason);
            std::vector<std::shared_ptr<Endpoint>> participants;
            std::optional<VideoFrameBuffer> frame;
            std::shared_ptr<const VideoPipelineCallbacks> handlers;
            {
                std::unique_lock lock(mutex);
                changed.wait_for(lock, std::chrono::milliseconds{5},
                                 [&] { return pending || !running.load(std::memory_order_acquire); });
                frame = std::move(pending);
                pending.reset();
                participants = endpoints;
                handlers = callbacks;
            }
            for (const auto &endpoint : participants) {
                auto session = endpoint->session.lock();
                if (!session || session->state() != SessionState::Connected || !initialize(*endpoint))
                    continue;
                const auto now = Clock::now();
                if (frame && (endpoint->lastSent == TimePoint{} ||
                              std::chrono::duration<double>(now - endpoint->lastSent).count() >=
                                  1.0 / endpoint->encoderConfig.framesPerSecond)) {
                    const auto rate = endpoint->bitrate.load();
                    if (rate != 0 && rate != endpoint->appliedBitrate) {
                        if (!endpoint->encoder->setRates(rate, endpoint->encoderConfig.framesPerSecond))
                            ++errors;
                        endpoint->appliedBitrate = rate;
                    }
                    auto status = endpoint->converter.toI420(frame->view(), endpoint->converted,
                                                             endpoint->encoderConfig.width,
                                                             endpoint->encoderConfig.height);
                    if (status) {
                        const auto result = endpoint->encoder->encode(endpoint->converted.view(),
                                                                      endpoint->forceKeyFrame.exchange(false),
                                                                      endpoint->payload);
                        endpoint->lastSent = now;
                        if (result && !result->skipped && !endpoint->payload.empty()) {
                            ++encoded;
                            status = session->sendVideoFrame(frame->timestamp, result->keyFrame,
                                                             endpoint->payload);
                            if (!status)
                                endpoint->forceKeyFrame.store(true);
                        } else if (!result) {
                            ++errors;
                            endpoint->forceKeyFrame.store(true);
                        }
                    } else {
                        ++errors;
                        report(status.error());
                    }
                }
                std::optional<EncodedVideoFrame> received;
                bool needsKeyFrame = false;
                {
                    const std::lock_guard lock(endpoint->mutex);
                    received = endpoint->jitter.pop(now, session->playoutClock().get());
                    needsKeyFrame = endpoint->jitter.needsKeyFrame();
                }
                if (needsKeyFrame && (endpoint->lastRequest == TimePoint{} ||
                                      now - endpoint->lastRequest >= std::chrono::milliseconds{250})) {
                    static_cast<void>(session->requestKeyFrame());
                    endpoint->lastRequest = now;
                }
                if (!received)
                    continue;
                VideoFrameView picture;
                const auto result = endpoint->decoder->decode(received->payload, picture);
                if (!result) {
                    ++errors;
                    endpoint->decoder->reset();
                    const std::lock_guard lock(endpoint->mutex);
                    endpoint->jitter.invalidate();
                    continue;
                }
                if (!*result)
                    continue;
                picture.timestamp = received->timestamp;
                ++decoded;
                if (config.outputFormat == PixelFormat::RGBA) {
                    if (!endpoint->converter.toRGBA(picture, endpoint->displayed)) {
                        ++errors;
                        continue;
                    }
                    picture = endpoint->displayed.view();
                }
                if (handlers && handlers->onRemoteVideoFrame)
                    handlers->onRemoteVideoFrame(session->remotePeerId(), picture);
            }
        }
    }
};
VideoPipeline::VideoPipeline(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VideoPipeline::~VideoPipeline() {
    stop();
}
Result<std::shared_ptr<VideoPipeline>> VideoPipeline::create(VideoPipelineConfig config) {
    if (!config.clock || config.encoder.width < 16 || config.encoder.height < 16 ||
        config.encoder.width > 16384 || config.encoder.height > 16384 || config.encoder.width % 2 ||
        config.encoder.height % 2 || !std::isfinite(config.encoder.framesPerSecond) ||
        config.encoder.framesPerSecond < 1 || config.encoder.framesPerSecond > 120 ||
        config.encoder.bitrateBps == 0 ||
        (config.outputFormat != PixelFormat::I420 && config.outputFormat != PixelFormat::RGBA))
        return RtcError::InvalidArgument;
    try {
        if (config.codecs.empty())
            if (auto codec = createOpenH264Codec())
                config.codecs.push_back(std::move(codec));
        for (const auto &codec : config.codecs)
            if (!codec)
                return RtcError::InvalidArgument;
        return std::shared_ptr<VideoPipeline>{new VideoPipeline(std::make_unique<Impl>(std::move(config)))};
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    }
}
Status VideoPipeline::attach(const std::shared_ptr<RtcSession> &session) {
    if (!session)
        return RtcError::InvalidArgument;
    if (session->state() != SessionState::New)
        return RtcError::InvalidState;
    if (impl_->find(session))
        return {};
    auto endpoint = std::make_shared<Impl::Endpoint>();
    endpoint->session = session;
    endpoint->jitter = VideoJitterBuffer{impl_->config.jitter};
    {
        const std::lock_guard lock(impl_->mutex);
        impl_->endpoints.push_back(std::move(endpoint));
    }
    session->setVideoHandler(shared_from_this());
    return {};
}
Status VideoPipeline::setCaptureSource(std::shared_ptr<IVideoCaptureSource> source) {
    if (isRunning())
        return RtcError::InvalidState;
    impl_->source = std::move(source);
    return {};
}
void VideoPipeline::setCallbacks(VideoPipelineCallbacks callbacks) {
    auto next = std::make_shared<const VideoPipelineCallbacks>(std::move(callbacks));
    const std::lock_guard lock(impl_->mutex);
    impl_->callbacks = std::move(next);
}
Status VideoPipeline::start() {
    if (impl_->running.exchange(true))
        return RtcError::InvalidState;
    try {
        impl_->worker = std::thread([this] { impl_->run(); });
    } catch (const std::system_error &) {
        impl_->running.store(false);
        return RtcError::InternalError;
    }
    if (impl_->source) {
        const auto weak = weak_from_this();
        VideoCaptureCallbacks callbacks;
        callbacks.onFrame = [weak](const VideoFrameView &frame) {
            if (auto self = weak.lock())
                static_cast<void>(self->submitFrame(frame));
        };
        // Capture errors are marshalled through the worker's normal error path by a pending flag.
        callbacks.onError = [weak](RtcError reason) {
            if (auto self = weak.lock()) {
                ++self->impl_->errors;
                self->impl_->captureError.store(reason);
            }
        };
        const auto &encoder = impl_->config.encoder;
        const auto status = impl_->source->start(
            {encoder.width, encoder.height, encoder.framesPerSecond, PixelFormat::Unknown},
            std::move(callbacks));
        if (!status) {
            stop();
            return status;
        }
    }
    return {};
}
void VideoPipeline::stop() {
    if (impl_->source)
        impl_->source->stop();
    impl_->running.store(false);
    if (impl_->worker.joinable()) {
        impl_->changed.notify_all();
        impl_->worker.join();
    }
    const std::lock_guard lock(impl_->mutex);
    impl_->pending.reset();
}
bool VideoPipeline::isRunning() const noexcept {
    return impl_->running.load();
}
Status VideoPipeline::submitFrame(const VideoFrameView &frame) {
    if (!isRunning())
        return RtcError::InvalidState;
    VideoFrameBuffer owned;
    const auto status = owned.copyFrom(frame);
    if (!status)
        return status;
    if (owned.captureTime == TimePoint{})
        owned.captureTime = Clock::now();
    owned.timestamp = impl_->config.clock->at(owned.captureTime);
    {
        const std::lock_guard lock(impl_->mutex);
        if (impl_->pending)
            ++impl_->dropped;
        impl_->pending = std::move(owned);
        ++impl_->submitted;
    }
    impl_->changed.notify_one();
    return {};
}
void VideoPipeline::requestKeyFrame() noexcept {
    const std::lock_guard lock(impl_->mutex);
    for (const auto &endpoint : impl_->endpoints)
        endpoint->forceKeyFrame.store(true);
}
VideoPipelineStats VideoPipeline::stats() const noexcept {
    return {impl_->submitted.load(), impl_->dropped.load(), impl_->encoded.load(), impl_->decoded.load(),
            impl_->errors.load()};
}
std::vector<VideoCapability> VideoPipeline::videoCapabilities() {
    std::vector<VideoCapability> result;
    const auto &settings = impl_->config.encoder;
    for (const auto &codec : impl_->config.codecs) {
        const auto &info = codec->info();
        result.push_back({info.name, static_cast<std::uint16_t>(std::min(settings.width, info.maxWidth)),
                          static_cast<std::uint16_t>(std::min(settings.height, info.maxHeight)),
                          static_cast<std::uint8_t>(
                              std::min(static_cast<int>(settings.framesPerSecond), info.maxFramesPerSecond)),
                          settings.bitrateBps});
    }
    return result;
}
void VideoPipeline::onVideoNegotiated(const std::shared_ptr<RtcSession> &session,
                                      const VideoStreamParameters &parameters) {
    if (auto endpoint = impl_->find(session)) {
        const std::lock_guard lock(endpoint->mutex);
        endpoint->parameters = parameters;
        endpoint->bitrate.store(std::min(session->targetVideoBitrate(), parameters.maxBitrateBps));
        for (const auto &codec : impl_->config.codecs)
            if (codec->info().name == parameters.codec) {
                endpoint->codec = codec;
                break;
            }
    }
    impl_->changed.notify_one();
}
void VideoPipeline::onVideoFrame(const std::shared_ptr<RtcSession> &session,
                                 const ReceivedVideoFrame &frame) {
    if (auto endpoint = impl_->find(session)) {
        const std::lock_guard lock(endpoint->mutex);
        if (frame.payloadType == endpoint->parameters.payloadType)
            endpoint->jitter.push({frame.frameNumber,
                                   frame.timestamp,
                                   frame.keyFrame,
                                   frame.payloadType,
                                   {frame.payload.begin(), frame.payload.end()},
                                   frame.arrival});
    }
    impl_->changed.notify_one();
}
void VideoPipeline::onKeyFrameRequested(const std::shared_ptr<RtcSession> &session) {
    if (auto endpoint = impl_->find(session))
        endpoint->forceKeyFrame.store(true);
}
void VideoPipeline::onTargetBitrateChanged(const std::shared_ptr<RtcSession> &session,
                                           std::uint32_t bitrate) {
    if (auto endpoint = impl_->find(session))
        endpoint->bitrate.store(bitrate);
}
void VideoPipeline::onSessionClosed(const std::shared_ptr<RtcSession> &session) {
    const std::lock_guard lock(impl_->mutex);
    std::erase_if(impl_->endpoints,
                  [&](const auto &endpoint) { return endpoint->session.lock() == session; });
}
} // namespace cyrtc
