#include <CyRTC/Audio/AudioPipeline.hpp>
#include <CyRTC/Audio/EchoCanceller.hpp>
#include <CyRTC/Audio/OpusCodec.hpp>
#include <cydsp/core/SpscQueue.h>
#include <cydsp/math/VectorOps.h>
#if CYRTC_HAVE_CYAUDIOCORE
#    include "AudioDeviceBridge.hpp"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <system_error>
#include <utility>

namespace cyrtc {
namespace {
constexpr std::size_t kBlock = 480;
constexpr std::size_t kFrame = 960;
struct CaptureBlock {
    std::array<float, kBlock> capture{}, render{};
    MediaTicks timestamp{0};
    TimePoint time{};
};
struct RenderBlock {
    std::array<float, kBlock> samples{};
};
static_assert(std::atomic<bool>::is_always_lock_free && std::atomic<std::uint64_t>::is_always_lock_free);
} // namespace
struct AudioPipeline::Impl {
    explicit Impl(AudioPipelineConfig configIn) : config(std::move(configIn)) {}
    struct Endpoint {
        std::weak_ptr<RtcSession> session;
        std::mutex mutex;
        AudioStreamParameters parameters;
        AudioJitterBuffer jitter;
        std::unique_ptr<IAudioEncoder> encoder;
        std::unique_ptr<IAudioDecoder> decoder;
        std::vector<std::uint8_t> payload;
        std::array<float, kFrame> decoded{};
        bool fec{false};
    };
    AudioPipelineConfig config;
    std::mutex endpointsMutex;
    std::vector<std::shared_ptr<Endpoint>> endpoints;
    cydsp::SpscQueue<CaptureBlock> captureQueue;
    cydsp::SpscQueue<RenderBlock> renderQueue;
    // Callback-owned state; reset only while the callback is stopped.
    CaptureBlock capture;
    RenderBlock render;
    std::size_t captureOffset{0}, renderOffset{kBlock};
    MediaTicks captureTimestamp{0};
    bool haveTimestamp{false};
    std::atomic<bool> running{false}, muted{false};
    std::atomic<std::uint64_t> dropped{0}, underruns{0}, encoded{0}, decoded{0}, concealed{0}, errors{0};
    std::thread worker;
    cydsp::VectorOps vectorOps;
#if CYRTC_HAVE_CYAUDIOCORE
    detail::AudioDeviceBridge devices;
#endif
    std::vector<std::shared_ptr<Endpoint>> snapshot() {
        const std::lock_guard lock(endpointsMutex);
        return endpoints;
    }
    std::shared_ptr<Endpoint> find(const std::shared_ptr<RtcSession> &session) {
        const std::lock_guard lock(endpointsMutex);
        for (const auto &endpoint : endpoints)
            if (endpoint->session.lock() == session)
                return endpoint;
        return {};
    }
    void run() {
        std::array<float, kFrame> microphone{}, mix{};
        std::array<float, kBlock> clean{};
        std::size_t half = 0;
        MediaTicks timestamp = 0;
        while (running.load(std::memory_order_acquire)) {
            CaptureBlock block;
            if (!captureQueue.pop(block)) {
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
                continue;
            }
            // A dropped capture block starts a fresh 20 ms frame instead of joining distant PCM.
            if (half != 0 && block.timestamp != timestamp + static_cast<MediaTicks>(kBlock))
                half = 0;
            if (half == 0)
                timestamp = block.timestamp;
            if (config.echoCancellation)
                config.echoCanceller->process(block.render, block.capture, clean);
            else
                std::copy(block.capture.begin(), block.capture.end(), clean.begin());
            std::copy(clean.begin(), clean.end(),
                      microphone.begin() + static_cast<std::ptrdiff_t>(half * kBlock));
            if (++half != 2)
                continue;
            half = 0;
            mix.fill(0.0F);
            for (const auto &endpoint : snapshot()) {
                auto session = endpoint->session.lock();
                if (!session || session->state() != SessionState::Connected)
                    continue;
                Result<std::size_t> bytes{RtcError::InvalidState};
                {
                    const std::lock_guard lock(endpoint->mutex);
                    if (!endpoint->encoder || !endpoint->decoder)
                        continue;
                    if (!muted.load(std::memory_order_relaxed)) {
                        static_cast<void>(
                            endpoint->encoder->setExpectedPacketLoss(session->stats().remoteAudioLossRatio));
                        bytes = endpoint->encoder->encode(microphone, endpoint->payload);
                        if (!bytes)
                            ++errors;
                        else if (*bytes != 0)
                            ++encoded;
                    }
                    endpoint->decoded.fill(0.0F);
                    const auto next = endpoint->jitter.pop(block.time);
                    Result<std::size_t> samples{std::size_t{0}};
                    switch (next.status) {
                    case AudioPopStatus::Frame:
                        samples = endpoint->decoder->decode(next.payload, endpoint->decoded);
                        if (samples)
                            ++decoded;
                        else {
                            ++errors;
                            samples = endpoint->decoder->conceal(endpoint->decoded);
                            ++concealed;
                        }
                        break;
                    case AudioPopStatus::Lost:
                        samples = endpoint->fec && !next.nextPayload.empty()
                                      ? endpoint->decoder->recover(next.nextPayload, endpoint->decoded)
                                      : endpoint->decoder->conceal(endpoint->decoded);
                        ++concealed;
                        break;
                    case AudioPopStatus::Underrun:
                        samples = endpoint->decoder->conceal(endpoint->decoded);
                        ++concealed;
                        break;
                    case AudioPopStatus::Buffering:
                        break;
                    }
                    if (!samples || (*samples != 0 && *samples != kFrame)) {
                        endpoint->decoded.fill(0.0F);
                        ++errors;
                    }
                    if (next.status != AudioPopStatus::Buffering)
                        session->playoutClock()->anchor(next.timestamp,
                                                        Clock::now() + std::chrono::milliseconds{20}, 0.9);
                    static_cast<void>(vectorOps.addScaled(endpoint->decoded, mix, 1.0F));
                }
                // payload belongs exclusively to this worker; network callbacks only change jitter.
                if (bytes && *bytes != 0)
                    static_cast<void>(session->sendAudioFrame(timestamp, {endpoint->payload.data(), *bytes}));
            }
            for (auto &sample : mix)
                sample = std::clamp(sample, -1.0F, 1.0F);
            for (std::size_t part = 0; part < 2; ++part) {
                RenderBlock output;
                std::copy_n(mix.begin() + static_cast<std::ptrdiff_t>(part * kBlock), kBlock,
                            output.samples.begin());
                static_cast<void>(renderQueue.push(output));
            }
        }
    }
};

AudioPipeline::AudioPipeline(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AudioPipeline::~AudioPipeline() {
    stop();
}
Result<std::shared_ptr<AudioPipeline>> AudioPipeline::create(AudioPipelineConfig config) {
    if (!config.clock || config.echo.sampleRate != 48000 || config.echo.frameSamples != kBlock ||
        config.jitter.frameDurationMs != 20)
        return RtcError::InvalidArgument;
    if (config.codecs.empty()) {
        if (auto opus = createOpusCodec())
            config.codecs.push_back(std::move(opus));
        config.codecs.push_back(createPcmuCodec());
    }
    for (const auto &codec : config.codecs) {
        if (!codec || codec->info().sampleRate != 48000 || codec->info().channels != 1 ||
            codec->info().frameDurationMs != 20)
            return RtcError::NotSupported;
    }
    try {
        if (config.echoCancellation && !config.echoCanceller)
            config.echoCanceller = std::make_shared<EchoCanceller>();
        if (config.echoCancellation) {
            const auto status = config.echoCanceller->prepare(config.echo);
            if (!status)
                return status.error();
        }
        auto impl = std::make_unique<Impl>(std::move(config));
        if (impl->captureQueue.prepare(16) != cydsp::Status::ok ||
            impl->renderQueue.prepare(4) != cydsp::Status::ok)
            return RtcError::OutOfMemory;
        return std::shared_ptr<AudioPipeline>{new AudioPipeline(std::move(impl))};
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    }
}
Status AudioPipeline::attach(const std::shared_ptr<RtcSession> &session) {
    if (!session)
        return RtcError::InvalidArgument;
    if (session->state() != SessionState::New)
        return RtcError::InvalidState;
    if (impl_->find(session))
        return {};
    auto endpoint = std::make_shared<Impl::Endpoint>();
    endpoint->session = session;
    {
        const std::lock_guard lock(impl_->endpointsMutex);
        impl_->endpoints.push_back(std::move(endpoint));
    }
    session->setAudioHandler(shared_from_this());
    return {};
}
Status AudioPipeline::start() {
    if (impl_->running.load())
        return RtcError::InvalidState;
#if !CYRTC_HAVE_CYAUDIOCORE
    if (impl_->config.useDevices)
        return RtcError::NotSupported;
#endif
    CaptureBlock unusedCapture;
    RenderBlock unusedRender;
    while (impl_->captureQueue.pop(unusedCapture)) {
    }
    while (impl_->renderQueue.pop(unusedRender)) {
    }
    impl_->captureOffset = 0;
    impl_->renderOffset = kBlock;
    impl_->haveTimestamp = false;
    if (impl_->config.echoCancellation)
        impl_->config.echoCanceller->reset();
    impl_->running.store(true, std::memory_order_release);
    try {
        impl_->worker = std::thread([this] { impl_->run(); });
    } catch (const std::system_error &) {
        impl_->running.store(false, std::memory_order_release);
        return RtcError::InternalError;
    }
#if CYRTC_HAVE_CYAUDIOCORE
    if (impl_->config.useDevices) {
        const auto status = impl_->devices.start(*this, impl_->config);
        if (!status) {
            stop();
            return status;
        }
    }
#endif
    return {};
}
void AudioPipeline::stop() {
#if CYRTC_HAVE_CYAUDIOCORE
    impl_->devices.stop();
#endif
    impl_->running.store(false, std::memory_order_release);
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
}
bool AudioPipeline::isRunning() const noexcept {
    return impl_->running.load(std::memory_order_acquire);
}
void AudioPipeline::setMuted(bool muted) noexcept {
    impl_->muted.store(muted, std::memory_order_relaxed);
}
AudioPipelineStats AudioPipeline::stats() const noexcept {
    return {impl_->dropped.load(), impl_->underruns.load(), impl_->encoded.load(),
            impl_->decoded.load(), impl_->concealed.load(), impl_->errors.load()};
}
void AudioPipeline::processAudio(cydsp::AudioBlock<const float> capture,
                                 cydsp::AudioBlock<float> render) noexcept {
    auto &s = *impl_;
    if (!s.running.load(std::memory_order_acquire) || !capture.isValid() || !render.isValid() ||
        capture.frames() != render.frames())
        return;
    for (std::size_t i = 0; i < render.frames(); ++i) {
        if (s.renderOffset == kBlock) {
            if (!s.renderQueue.pop(s.render)) {
                s.render.samples.fill(0);
                ++s.underruns;
            }
            s.renderOffset = 0;
        }
        float microphone = 0.0F, reference = 0.0F;
        for (std::size_t ch = 0; ch < capture.channels(); ++ch)
            microphone += capture.channel(ch)[i];
        if (capture.channels() != 0)
            microphone /= static_cast<float>(capture.channels());
        for (std::size_t ch = 0; ch < render.channels(); ++ch) {
            auto &value = render.channel(ch)[i];
            value = std::clamp(value + s.render.samples[s.renderOffset], -1.0F, 1.0F);
            reference += value;
        }
        if (render.channels() != 0)
            reference /= static_cast<float>(render.channels());
        ++s.renderOffset;
        if (s.captureOffset == 0) {
            s.capture.time = Clock::now();
            if (!s.haveTimestamp) {
                s.captureTimestamp = s.config.clock->at(s.capture.time);
                s.haveTimestamp = true;
            }
            s.capture.timestamp = s.captureTimestamp;
            s.config.clock->anchor(s.captureTimestamp, s.capture.time, 0.98);
        }
        s.capture.capture[s.captureOffset] = std::isfinite(microphone) ? microphone : 0.0F;
        s.capture.render[s.captureOffset] = std::isfinite(reference) ? reference : 0.0F;
        if (++s.captureOffset == kBlock) {
            if (!s.captureQueue.push(s.capture))
                ++s.dropped;
            s.captureTimestamp += static_cast<MediaTicks>(kBlock);
            s.captureOffset = 0;
        }
    }
}
std::vector<AudioCapability> AudioPipeline::audioCapabilities() {
    std::vector<AudioCapability> result;
    for (const auto &codec : impl_->config.codecs) {
        const auto &info = codec->info();
        result.push_back(
            {info.name, info.sampleRate, info.channels, info.frameDurationMs, info.maxBitrateBps});
    }
    return result;
}
void AudioPipeline::onAudioNegotiated(const std::shared_ptr<RtcSession> &session,
                                      const AudioStreamParameters &p) {
    auto endpoint = impl_->find(session);
    if (!endpoint)
        return;
    for (const auto &codec : impl_->config.codecs) {
        if (codec->info().name != p.codec)
            continue;
        AudioEncoderConfig config;
        config.bitrateBps = std::min(impl_->config.bitrateBps, p.maxBitrateBps);
        auto encoder = codec->createEncoder(config);
        auto decoder = codec->createDecoder({p.sampleRate, p.channels, p.frameDurationMs});
        if (!encoder || !decoder) {
            ++impl_->errors;
            return;
        }
        const std::lock_guard lock(endpoint->mutex);
        endpoint->parameters = p;
        endpoint->encoder = std::move(encoder).value();
        endpoint->decoder = std::move(decoder).value();
        endpoint->payload.resize(endpoint->encoder->maxPayloadSize());
        endpoint->jitter = AudioJitterBuffer{impl_->config.jitter};
        endpoint->fec = codec->info().hasForwardErrorCorrection;
        return;
    }
}
void AudioPipeline::onAudioFrame(const std::shared_ptr<RtcSession> &session,
                                 const ReceivedAudioFrame &frame) {
    if (auto endpoint = impl_->find(session)) {
        const std::lock_guard lock(endpoint->mutex);
        if (endpoint->decoder && frame.payloadType == endpoint->parameters.payloadType)
            endpoint->jitter.push(frame.frameNumber, frame.timestamp, frame.payload, frame.arrival);
    }
}
void AudioPipeline::onSessionClosed(const std::shared_ptr<RtcSession> &session) {
    const std::lock_guard lock(impl_->endpointsMutex);
    std::erase_if(impl_->endpoints,
                  [&](const auto &endpoint) { return endpoint->session.lock() == session; });
}
} // namespace cyrtc
