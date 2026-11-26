#include <CyRTC/Core/RtcSession.hpp>

#include "Core/Signalling.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>
#include <utility>

namespace cyrtc {

namespace {

using cytransport::IPeerSession;
using cytransport::IStream;
using cytransport::TransportError;

/// Counts what arrived against what the sequence numbers say was sent.
struct LossTracker {
    void onPacket(std::uint16_t sequence) noexcept {
        const std::int64_t extended = unwrapper.unwrap(sequence);
        if (!started) {
            started = true;
            base = extended;
            highest = extended;
            reportedHighest = extended - 1;
        } else if (extended > highest) {
            highest = extended;
        }
        ++received;
        ++intervalReceived;
    }

    /// Loss since the previous call, in [0, 1].
    [[nodiscard]] float takeIntervalLoss() noexcept {
        if (!started) {
            return 0.0F;
        }
        const std::int64_t expected = highest - reportedHighest;
        reportedHighest = highest;
        const std::uint64_t got = std::exchange(intervalReceived, 0);
        if (expected <= 0) {
            return 0.0F;
        }
        // Duplicates and late arrivals can make `got` exceed `expected`: that is no loss.
        const double lost = static_cast<double>(expected) - static_cast<double>(got);
        return static_cast<float>(std::clamp(lost / static_cast<double>(expected), 0.0, 1.0));
    }

    [[nodiscard]] std::uint64_t totalLost() const noexcept {
        if (!started) {
            return 0;
        }
        const auto expected = static_cast<std::uint64_t>(highest - base + 1);
        return expected > received ? expected - received : 0;
    }

    Unwrapper<std::uint16_t> unwrapper;
    bool started{false};
    std::int64_t base{0};
    std::int64_t highest{0};
    std::int64_t reportedHighest{0};
    std::uint64_t received{0};
    std::uint64_t intervalReceived{0};
};

/// Interarrival jitter of RFC 3550, in milliseconds.
struct JitterEstimator {
    void onPacket(TimePoint arrival, MediaTicks timestamp) noexcept {
        if (!started) {
            epoch = arrival;
        }
        const double transit = std::chrono::duration<double, std::milli>(arrival - epoch).count() -
                               static_cast<double>(ticksToMicros(timestamp)) / 1000.0;
        if (started) {
            jitterMs += (std::abs(transit - lastTransit) - jitterMs) / 16.0;
        }
        lastTransit = transit;
        started = true;
    }

    bool started{false};
    TimePoint epoch{};
    double lastTransit{0.0};
    double jitterMs{0.0};
};

/// Why a call ended, from the reason its signalling stream closed with.
[[nodiscard]] RtcError closeReasonFromStream(TransportError reason, bool negotiating) noexcept {
    switch (reason) {
    case TransportError::None:
        // A stream closed cleanly before the answer is a refusal without an explanation.
        return negotiating ? RtcError::NegotiationFailed : RtcError::None;
    case TransportError::ProtocolNotSupported:
        return RtcError::NotSupported; // The remote application has no CyRTC handler.
    default:
        return RtcError::TransportFailure;
    }
}

constexpr std::size_t kAudio = 0;
constexpr std::size_t kVideo = 1;

} // namespace

// ---------------------------------------------------------------------------------------------------
// Implementation
// ---------------------------------------------------------------------------------------------------

struct RtcSession::Impl {
    Impl(std::shared_ptr<IPeerSession> peerIn, std::shared_ptr<IStream> streamIn, SessionRole roleIn,
         const RtcSessionConfig &configIn)
        : peer(std::move(peerIn)), role(roleIn), config(configIn), bitrate(configIn.bitrate),
          stream(std::move(streamIn)), audioAssembler(configIn.assembler),
          videoAssembler(configIn.assembler) {}

    // --- Lifecycle ---------------------------------------------------------------------------------
    Status start(const std::shared_ptr<RtcSession> &session);
    void close(const std::shared_ptr<RtcSession> &session, RtcError reason, bool sendBye);
    void becomeConnected(const std::shared_ptr<RtcSession> &session, const NegotiatedMedia &media);

    // --- Signalling --------------------------------------------------------------------------------
    Status sendSignal(const detail::SignalBytes &message);
    void flushSignals();
    void onStreamData(const std::shared_ptr<RtcSession> &session, std::span<const std::uint8_t> data);
    void onStreamClosed(const std::shared_ptr<RtcSession> &session, TransportError reason);
    void onOffer(const std::shared_ptr<RtcSession> &session, std::span<const std::uint8_t> body);
    void onAnswer(const std::shared_ptr<RtcSession> &session, std::span<const std::uint8_t> body);

    // --- Media -------------------------------------------------------------------------------------
    Status sendFrame(const std::shared_ptr<RtcSession> &session, MediaKind kind, MediaTicks timestamp,
                     bool keyFrame, std::span<const std::uint8_t> payload);
    [[nodiscard]] std::optional<std::uint32_t> updateBitrate(TimePoint now);
    void onDatagram(const std::shared_ptr<RtcSession> &session, std::span<const std::uint8_t> datagram);
    void onMediaPacket(const std::shared_ptr<RtcSession> &session, const PacketView &packet,
                       std::size_t datagramSize, TimePoint now);
    void sendFeedbackIfDue(TimePoint now);

    // Fixed at construction.
    const std::shared_ptr<IPeerSession> peer;
    const SessionRole role;
    const RtcSessionConfig config;
    const std::shared_ptr<MediaClock> playoutClock = std::make_shared<MediaClock>();

    // State of the call. Never held while calling out of the library.
    mutable std::mutex mutex;
    SessionState state{SessionState::New};
    MediaCapabilities localCapabilities;
    NegotiatedMedia negotiated;
    std::shared_ptr<const RtcSessionCallbacks> callbacks;
    std::weak_ptr<IAudioSessionHandler> audioHandler;
    std::weak_ptr<IVideoSessionHandler> videoHandler;
    MediaState localMediaState;
    float remoteAudioLoss{0.0F};
    float remoteVideoLoss{0.0F};
    std::uint64_t keyFrameRequestsSent{0};
    std::uint64_t keyFrameRequestsReceived{0};
    std::uint64_t malformedPackets{0};
    BitrateController bitrate;
    bool haveBitrateUpdate{false};
    TimePoint lastBitrateUpdate{};
    std::uint32_t notifiedBitrate{0};
    LinkMetrics lastLink{};
    std::atomic<std::uint32_t> targetBitrate{0};

    // Everything written to the transport, so that packets and signals leave in a defined order.
    std::mutex sendMutex;
    std::shared_ptr<IStream> stream;
    std::vector<std::uint8_t> pendingSignals; ///< Refused with BufferFull, waiting for onWritable.
    std::array<FramePacketizer, 2> packetizers;
    std::array<std::uint16_t, 2> frameNumbers{};
    std::array<MediaFlowStats, 2> sentFlows{};
    std::uint16_t feedbackSequence{0};
    std::array<std::uint8_t, kPacketHeaderSize + kReceiverReportSize> feedbackScratch{};

    // Receive path. Only the transport's backend thread feeds it; the lock is for stats().
    mutable std::mutex receiveMutex;
    detail::SignalParser parser;
    FrameAssembler audioAssembler;
    FrameAssembler videoAssembler;
    Unwrapper<std::uint32_t> timestamps; ///< One for both kinds: they share the media timeline.
    std::array<LossTracker, 2> loss;
    JitterEstimator audioJitter;
    std::array<MediaFlowStats, 2> received{};
    bool haveFeedback{false};
    TimePoint lastFeedback{};
    std::uint64_t reportedVideoDrops{0};
};

Status RtcSession::Impl::start(const std::shared_ptr<RtcSession> &session) {
    std::shared_ptr<IAudioSessionHandler> audio;
    std::shared_ptr<IVideoSessionHandler> video;
    {
        const std::lock_guard lock(mutex);
        if (state != SessionState::New) {
            return RtcError::InvalidState;
        }
        audio = audioHandler.lock();
        video = videoHandler.lock();
    }

    // The handlers are user code: asked without holding a lock.
    MediaCapabilities capabilities;
    if (audio) {
        capabilities.audio = audio->audioCapabilities();
    }
    if (video) {
        capabilities.video = video->videoCapabilities();
    }
    if (capabilities.audio.empty() && capabilities.video.empty()) {
        return RtcError::NoCommonCodec;
    }

    std::shared_ptr<IStream> signalling;
    if (role == SessionRole::Offerer) {
        // Realtime: key frame requests travel on this stream and must not queue behind file
        // transfers that share the transport session.
        cytransport::Result<std::shared_ptr<IStream>> opened =
            peer->openStream(kProtocolId, cytransport::StreamPriority::Realtime);
        if (!opened) {
            return fromTransportError(opened.error());
        }
        signalling = std::move(opened).value();
    }

    {
        const std::lock_guard lock(mutex);
        if (state != SessionState::New) {
            if (signalling) {
                signalling->abort(); // Lost a race with another start() or with close().
            }
            return RtcError::InvalidState;
        }
        state = SessionState::Negotiating;
        localCapabilities = capabilities;
    }
    {
        const std::lock_guard lock(sendMutex);
        if (signalling) {
            stream = signalling;
        } else {
            signalling = stream;
        }
    }

    // The transport owns these handlers: they refer to the session weakly, so the session dies when
    // the application lets go of it, and a callback that arrives afterwards does nothing.
    const std::weak_ptr<RtcSession> weak = session;
    peer->setDatagramHandler(config.datagramChannel,
                             [weak](std::uint8_t, std::span<const std::uint8_t> payload) {
                                 if (const std::shared_ptr<RtcSession> self = weak.lock()) {
                                     self->impl_->onDatagram(self, payload);
                                 }
                             });

    cytransport::StreamCallbacks streamCallbacks;
    streamCallbacks.onData = [weak](std::span<const std::uint8_t> data) {
        if (const std::shared_ptr<RtcSession> self = weak.lock()) {
            self->impl_->onStreamData(self, data);
        }
    };
    streamCallbacks.onWritable = [weak] {
        if (const std::shared_ptr<RtcSession> self = weak.lock()) {
            self->impl_->flushSignals();
        }
    };
    streamCallbacks.onClosed = [weak](TransportError reason) {
        if (const std::shared_ptr<RtcSession> self = weak.lock()) {
            self->impl_->onStreamClosed(self, reason);
        }
    };
    signalling->setCallbacks(std::move(streamCallbacks));

    if (role == SessionRole::Offerer) {
        if (const Status sent = sendSignal(detail::encodeOffer(capabilities)); !sent) {
            close(session, sent.error(), false);
            return sent;
        }
    }

    std::shared_ptr<const RtcSessionCallbacks> handlers;
    {
        const std::lock_guard lock(mutex);
        handlers = callbacks;
    }
    if (handlers && handlers->onStateChanged) {
        handlers->onStateChanged(SessionState::Negotiating, RtcError::None);
    }
    return {};
}

void RtcSession::Impl::close(const std::shared_ptr<RtcSession> &session, RtcError reason, bool sendBye) {
    std::shared_ptr<IAudioSessionHandler> audio;
    std::shared_ptr<IVideoSessionHandler> video;
    std::shared_ptr<const RtcSessionCallbacks> handlers;
    bool wasStarted = false;
    {
        const std::lock_guard lock(mutex);
        if (state == SessionState::Closed) {
            return;
        }
        wasStarted = state != SessionState::New;
        state = SessionState::Closed;
        audio = audioHandler.lock();
        video = videoHandler.lock();
        handlers = callbacks;
    }

    std::shared_ptr<IStream> signalling;
    {
        const std::lock_guard lock(sendMutex);
        signalling = stream;
        pendingSignals.clear();
        if (sendBye && wasStarted && signalling) {
            // Best effort: when the stream is full the close below still tells the peer.
            static_cast<void>(signalling->send(detail::encodeBye(reason)));
        }
    }
    if (signalling) {
        signalling->close(); // Graceful: the Bye already accepted is delivered first.
    }
    if (wasStarted) {
        peer->setDatagramHandler(config.datagramChannel, {});
    }

    // `session` is null when the close comes from the destructor: nobody can be handed a session
    // that is being destroyed.
    if (session) {
        if (audio) {
            audio->onSessionClosed(session);
        }
        if (video) {
            video->onSessionClosed(session);
        }
        if (handlers && handlers->onStateChanged) {
            handlers->onStateChanged(SessionState::Closed, reason);
        }
    }
}

void RtcSession::Impl::becomeConnected(const std::shared_ptr<RtcSession> &session,
                                       const NegotiatedMedia &media) {
    std::shared_ptr<IAudioSessionHandler> audio;
    std::shared_ptr<IVideoSessionHandler> video;
    std::shared_ptr<const RtcSessionCallbacks> handlers;
    MediaState mediaState;
    {
        const std::lock_guard lock(mutex);
        if (state != SessionState::Negotiating) {
            return;
        }
        state = SessionState::Connected;
        negotiated = media;
        if (media.video) {
            const std::uint32_t highest = std::min(config.bitrate.maxBitrateBps, media.video->maxBitrateBps);
            const std::uint32_t lowest = std::min(config.bitrate.minBitrateBps, highest);
            bitrate.setLimits(lowest, highest);
            notifiedBitrate = bitrate.bitrateBps();
            targetBitrate.store(notifiedBitrate, std::memory_order_relaxed);
        }
        audio = audioHandler.lock();
        video = videoHandler.lock();
        handlers = callbacks;
        mediaState = localMediaState;
    }

    if (media.audio && audio) {
        audio->onAudioNegotiated(session, *media.audio);
    }
    if (media.video && video) {
        video->onVideoNegotiated(session, *media.video);
    }
    if (handlers && handlers->onNegotiated) {
        handlers->onNegotiated(media);
    }
    if (handlers && handlers->onStateChanged) {
        handlers->onStateChanged(SessionState::Connected, RtcError::None);
    }
    if (mediaState != MediaState{}) {
        static_cast<void>(sendSignal(detail::encodeMediaState(mediaState)));
    }
}

// --- Signalling ------------------------------------------------------------------------------------

Status RtcSession::Impl::sendSignal(const detail::SignalBytes &message) {
    const std::lock_guard lock(sendMutex);
    if (!stream) {
        return RtcError::Closed;
    }
    if (!pendingSignals.empty()) {
        // Earlier messages are still waiting: keep the order.
        if (message.size() > pendingSignals.max_size() - pendingSignals.size())
            return RtcError::BufferFull;
        pendingSignals.reserve(pendingSignals.size() + message.size());
        for (const std::uint8_t byte : message)
            pendingSignals.push_back(byte);
        return {};
    }
    const cytransport::Status sent = stream->send(message);
    if (sent) {
        return {};
    }
    if (sent.error() == TransportError::BufferFull) {
        pendingSignals.assign(message.begin(), message.end());
        return {}; // Leaves from flushSignals(), on onWritable.
    }
    return fromTransportError(sent.error());
}

void RtcSession::Impl::flushSignals() {
    const std::lock_guard lock(sendMutex);
    if (!stream || pendingSignals.empty()) {
        return;
    }
    const cytransport::Status sent = stream->send(pendingSignals);
    if (sent || sent.error() != TransportError::BufferFull) {
        pendingSignals.clear(); // Delivered, or the stream is gone and onClosed will say so.
    }
}

void RtcSession::Impl::onStreamData(const std::shared_ptr<RtcSession> &session,
                                    std::span<const std::uint8_t> data) {
    parser.feed(data);
    std::uint8_t type = 0;
    std::span<const std::uint8_t> body;
    while (parser.next(type, body)) {
        switch (static_cast<detail::SignalType>(type)) {
        case detail::SignalType::Offer:
            onOffer(session, body);
            break;
        case detail::SignalType::Answer:
            onAnswer(session, body);
            break;
        case detail::SignalType::KeyFrameRequest: {
            std::shared_ptr<IVideoSessionHandler> video;
            {
                const std::lock_guard lock(mutex);
                if (state != SessionState::Connected) {
                    break;
                }
                ++keyFrameRequestsReceived;
                video = videoHandler.lock();
            }
            if (video) {
                video->onKeyFrameRequested(session);
            }
            break;
        }
        case detail::SignalType::MediaState: {
            const Result<MediaState> remote = detail::decodeMediaState(body);
            std::shared_ptr<const RtcSessionCallbacks> handlers;
            {
                const std::lock_guard lock(mutex);
                handlers = callbacks;
            }
            if (remote && handlers && handlers->onRemoteMediaState) {
                handlers->onRemoteMediaState(*remote);
            }
            break;
        }
        case detail::SignalType::Bye:
            close(session, detail::decodeBye(body), false);
            return; // Nothing after a Bye matters.
        default:
            break; // A message from a newer minor version: skipped.
        }
    }
}

void RtcSession::Impl::onStreamClosed(const std::shared_ptr<RtcSession> &session, TransportError reason) {
    bool negotiating = false;
    {
        const std::lock_guard lock(mutex);
        negotiating = state == SessionState::Negotiating;
    }
    close(session, closeReasonFromStream(reason, negotiating), false);
}

void RtcSession::Impl::onOffer(const std::shared_ptr<RtcSession> &session,
                               std::span<const std::uint8_t> body) {
    MediaCapabilities local;
    {
        const std::lock_guard lock(mutex);
        if (role != SessionRole::Answerer || state != SessionState::Negotiating) {
            return;
        }
        local = localCapabilities;
    }
    const Result<MediaCapabilities> offered = detail::decodeOffer(body);
    if (!offered) {
        static_cast<void>(sendSignal(detail::encodeAnswer(RtcError::NegotiationFailed, {})));
        close(session, RtcError::NegotiationFailed, false);
        return;
    }
    const NegotiatedMedia media = negotiate(*offered, local);
    if (media.empty()) {
        static_cast<void>(sendSignal(detail::encodeAnswer(RtcError::NoCommonCodec, {})));
        close(session, RtcError::NoCommonCodec, false);
        return;
    }
    if (const Status sent = sendSignal(detail::encodeAnswer(RtcError::None, media)); !sent) {
        close(session, sent.error(), false);
        return;
    }
    becomeConnected(session, media);
}

void RtcSession::Impl::onAnswer(const std::shared_ptr<RtcSession> &session,
                                std::span<const std::uint8_t> body) {
    MediaCapabilities local;
    {
        const std::lock_guard lock(mutex);
        if (role != SessionRole::Offerer || state != SessionState::Negotiating) {
            return;
        }
        local = localCapabilities;
    }
    Result<detail::Answer> decoded = detail::decodeAnswer(body);
    if (!decoded) {
        close(session, RtcError::NegotiationFailed, true);
        return;
    }
    if (decoded->status != RtcError::None) {
        const RtcError reason = decoded->status == RtcError::NoCommonCodec ? RtcError::NoCommonCodec
                                                                           : RtcError::NegotiationFailed;
        close(session, reason, false);
        return;
    }

    // The answer may only choose among what was offered, and may only tighten the limits.
    NegotiatedMedia media = std::move(decoded->media);
    if (media.audio) {
        AudioStreamParameters &audio = *media.audio;
        if (audio.payloadType >= local.audio.size()) {
            close(session, RtcError::NegotiationFailed, true);
            return;
        }
        const AudioCapability &offered = local.audio[audio.payloadType];
        if (audio.codec != offered.codec || audio.sampleRate != offered.sampleRate ||
            audio.channels != offered.channels || audio.frameDurationMs != offered.frameDurationMs) {
            close(session, RtcError::NegotiationFailed, true);
            return;
        }
        audio.maxBitrateBps = std::min(audio.maxBitrateBps, offered.maxBitrateBps);
    }
    if (media.video) {
        VideoStreamParameters &video = *media.video;
        if (video.payloadType >= local.video.size() || video.codec != local.video[video.payloadType].codec ||
            video.maxWidth == 0 || video.maxHeight == 0 || video.maxFramesPerSecond == 0) {
            close(session, RtcError::NegotiationFailed, true);
            return;
        }
        const VideoCapability &offered = local.video[video.payloadType];
        video.maxWidth = std::min(video.maxWidth, offered.maxWidth);
        video.maxHeight = std::min(video.maxHeight, offered.maxHeight);
        video.maxFramesPerSecond = std::min(video.maxFramesPerSecond, offered.maxFramesPerSecond);
        video.maxBitrateBps = std::min(video.maxBitrateBps, offered.maxBitrateBps);
    }
    if (media.empty()) {
        close(session, RtcError::NoCommonCodec, true);
        return;
    }
    becomeConnected(session, media);
}

// --- Sending media ---------------------------------------------------------------------------------

Status RtcSession::Impl::sendFrame(const std::shared_ptr<RtcSession> &session, MediaKind kind,
                                   MediaTicks timestamp, bool keyFrame,
                                   std::span<const std::uint8_t> payload) {
    const std::size_t index = kind == MediaKind::Audio ? kAudio : kVideo;
    std::uint8_t payloadType = 0;
    {
        const std::lock_guard lock(mutex);
        if (state == SessionState::Closed) {
            return RtcError::Closed;
        }
        if (state != SessionState::Connected) {
            return RtcError::InvalidState;
        }
        if (kind == MediaKind::Audio) {
            if (!negotiated.audio) {
                return RtcError::InvalidState;
            }
            payloadType = negotiated.audio->payloadType;
        } else {
            if (!negotiated.video) {
                return RtcError::InvalidState;
            }
            payloadType = negotiated.video->payloadType;
        }
    }

    // Video is what the bitrate adaptation steers, so its send path is where the link is sampled:
    // no timer, no extra thread, and the encoder hears about a change right before its next frame.
    if (kind == MediaKind::Video) {
        if (const std::optional<std::uint32_t> changed = updateBitrate(Clock::now())) {
            std::shared_ptr<IVideoSessionHandler> video;
            {
                const std::lock_guard lock(mutex);
                video = videoHandler.lock();
            }
            if (video && session) {
                video->onTargetBitrateChanged(session, *changed);
            }
        }
    }

    const std::lock_guard lock(sendMutex);
    // Read for every frame: the path MTU may change during the call.
    const std::size_t maxDatagram = peer->maxDatagramSize();
    if (maxDatagram == 0) {
        return RtcError::NotSupported;
    }

    FrameDescriptor frame;
    frame.kind = kind == MediaKind::Audio ? PacketKind::Audio : PacketKind::Video;
    frame.payloadType = payloadType;
    frame.keyFrame = keyFrame;
    frame.timestamp = static_cast<std::uint32_t>(static_cast<std::uint64_t>(timestamp));
    frame.frameNumber = frameNumbers[index]++;

    MediaFlowStats &flow = sentFlows[index];
    TransportError transportError = TransportError::None;
    const Result<std::size_t> packets =
        packetizers[index].packetize(frame, payload, maxDatagram, [&](std::span<const std::uint8_t> packet) {
            const cytransport::Status status = peer->sendDatagram(config.datagramChannel, packet);
            if (!status) {
                transportError = status.error();
                return false;
            }
            ++flow.packetsSent;
            flow.bytesSent += packet.size();
            return true;
        });
    if (!packets) {
        return transportError != TransportError::None ? fromTransportError(transportError) : packets.error();
    }
    ++flow.framesSent;
    return {};
}

std::optional<std::uint32_t> RtcSession::Impl::updateBitrate(TimePoint now) {
    {
        const std::lock_guard lock(mutex);
        if (!negotiated.video) {
            return std::nullopt;
        }
        if (haveBitrateUpdate && now - lastBitrateUpdate < config.bitrateUpdateInterval) {
            return std::nullopt;
        }
        haveBitrateUpdate = true;
        lastBitrateUpdate = now;
    }

    const LinkMetrics link = peer->metrics(); // Backend code: called without our lock.

    const std::lock_guard lock(mutex);
    const BitrateDecision decision = bitrate.update(link, static_cast<double>(remoteVideoLoss), now);
    lastLink = link;
    targetBitrate.store(decision.bitrateBps, std::memory_order_relaxed);

    // Encoders pay for a rate change (rate control reset): small moves are not worth telling.
    const std::uint32_t threshold = std::max<std::uint32_t>(notifiedBitrate / 50, 5000);
    const std::uint32_t difference = decision.bitrateBps > notifiedBitrate
                                         ? decision.bitrateBps - notifiedBitrate
                                         : notifiedBitrate - decision.bitrateBps;
    if (difference < threshold) {
        return std::nullopt;
    }
    notifiedBitrate = decision.bitrateBps;
    return decision.bitrateBps;
}

// --- Receiving media -------------------------------------------------------------------------------

void RtcSession::Impl::onDatagram(const std::shared_ptr<RtcSession> &session,
                                  std::span<const std::uint8_t> datagram) {
    const TimePoint now = Clock::now();
    const Result<PacketView> parsed = parsePacket(datagram);
    if (!parsed) {
        const std::lock_guard lock(mutex);
        ++malformedPackets;
        return;
    }

    if (parsed->header.kind == PacketKind::Feedback) {
        if (parsed->header.payloadType == kFeedbackReceiverReport) {
            if (const Result<ReceiverReport> report = parseReceiverReport(parsed->payload)) {
                const std::lock_guard lock(mutex);
                remoteAudioLoss = report->audioLossRatio;
                remoteVideoLoss = report->videoLossRatio;
            }
        }
    } else {
        onMediaPacket(session, *parsed, datagram.size(), now);
    }
    sendFeedbackIfDue(now);
}

void RtcSession::Impl::onMediaPacket(const std::shared_ptr<RtcSession> &session, const PacketView &packet,
                                     std::size_t datagramSize, TimePoint now) {
    const bool isAudio = packet.header.kind == PacketKind::Audio;
    const std::size_t index = isAudio ? kAudio : kVideo;

    std::shared_ptr<IAudioSessionHandler> audio;
    std::shared_ptr<IVideoSessionHandler> video;
    {
        const std::lock_guard lock(mutex);
        // Media can outrun the answer on the calling side (datagrams and the stream are separate
        // paths). Those first packets are dropped; video recovers with a key frame request.
        if (state != SessionState::Connected) {
            return;
        }
        if (isAudio) {
            if (!negotiated.audio || negotiated.audio->payloadType != packet.header.payloadType) {
                return;
            }
            audio = audioHandler.lock();
        } else {
            if (!negotiated.video || negotiated.video->payloadType != packet.header.payloadType) {
                return;
            }
            video = videoHandler.lock();
        }
    }

    ReceivedAudioFrame audioFrame;
    ReceivedVideoFrame videoFrame;
    bool complete = false;
    {
        const std::lock_guard lock(receiveMutex);
        MediaFlowStats &flow = received[index];
        ++flow.packetsReceived;
        flow.bytesReceived += datagramSize;
        loss[index].onPacket(packet.header.sequence);
        const MediaTicks timestamp = timestamps.unwrap(packet.header.timestamp);
        if (isAudio && (!packet.header.fragmented || packet.header.fragmentIndex == 0)) {
            audioJitter.onPacket(now, timestamp);
        }

        FrameAssembler &assembler = isAudio ? audioAssembler : videoAssembler;
        const AssembledFrame *frame = assembler.push(packet, now);
        flow.framesDropped = assembler.stats().framesDropped;
        flow.packetsLost = loss[index].totalLost();
        if (frame != nullptr) {
            ++flow.framesReceived;
            complete = true;
            if (isAudio) {
                audioFrame.frameNumber = frame->extendedFrameNumber;
                audioFrame.timestamp = timestamp;
                audioFrame.payloadType = frame->payloadType;
                audioFrame.payload = frame->payload;
                audioFrame.arrival = now;
            } else {
                videoFrame.frameNumber = frame->extendedFrameNumber;
                videoFrame.timestamp = timestamp;
                videoFrame.payloadType = frame->payloadType;
                videoFrame.keyFrame = frame->keyFrame;
                videoFrame.payload = frame->payload;
                videoFrame.arrival = now;
            }
        }
    }

    // The frame points into the assembler, which only this thread feeds: it stays valid for the
    // handler without holding the lock.
    if (complete) {
        if (isAudio && audio) {
            audio->onAudioFrame(session, audioFrame);
        } else if (!isAudio && video) {
            video->onVideoFrame(session, videoFrame);
        }
    }
}

void RtcSession::Impl::sendFeedbackIfDue(TimePoint now) {
    ReceiverReport report;
    {
        const std::lock_guard lock(receiveMutex);
        if (!haveFeedback) {
            haveFeedback = true;
            lastFeedback = now;
            return;
        }
        if (now - lastFeedback < config.feedbackInterval) {
            return;
        }
        lastFeedback = now;
        report.audioLossRatio = loss[kAudio].takeIntervalLoss();
        report.videoLossRatio = loss[kVideo].takeIntervalLoss();
        report.audioJitterMs = static_cast<std::uint32_t>(std::lround(std::max(audioJitter.jitterMs, 0.0)));
        const std::uint64_t dropped = received[kVideo].framesDropped;
        report.videoFramesDropped = static_cast<std::uint32_t>(dropped - reportedVideoDrops);
        reportedVideoDrops = dropped;
        received[kAudio].lossRatio = report.audioLossRatio;
        received[kVideo].lossRatio = report.videoLossRatio;
    }
    {
        const std::lock_guard lock(mutex);
        if (state != SessionState::Connected) {
            return;
        }
    }
    const std::lock_guard lock(sendMutex);
    const std::size_t size = writeReceiverReport(report, feedbackSequence++, feedbackScratch);
    if (size != 0) {
        // Unreliable by design: the next report replaces a lost one.
        static_cast<void>(peer->sendDatagram(config.datagramChannel, std::span(feedbackScratch).first(size)));
    }
}

// ---------------------------------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------------------------------

namespace {

[[nodiscard]] Status checkPeerSession(const std::shared_ptr<IPeerSession> &peerSession) {
    if (!peerSession) {
        return RtcError::InvalidArgument;
    }
    if (!peerSession->isConnected()) {
        return RtcError::Closed;
    }
    if (peerSession->maxDatagramSize() == 0) {
        return RtcError::NotSupported;
    }
    return {};
}

} // namespace

RtcSession::RtcSession(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

RtcSession::~RtcSession() {
    impl_->close(nullptr, RtcError::None, true);
}

Result<std::shared_ptr<RtcSession>> RtcSession::offer(std::shared_ptr<IPeerSession> peerSession,
                                                      const RtcSessionConfig &config) {
    if (const Status usable = checkPeerSession(peerSession); !usable) {
        return usable.error();
    }
    auto impl = std::make_unique<Impl>(std::move(peerSession), nullptr, SessionRole::Offerer, config);
    return std::shared_ptr<RtcSession>(new RtcSession(std::move(impl)));
}

Result<std::shared_ptr<RtcSession>> RtcSession::answer(std::shared_ptr<IPeerSession> peerSession,
                                                       std::shared_ptr<IStream> stream,
                                                       const RtcSessionConfig &config) {
    if (!stream || stream->protocolId() != kProtocolId) {
        return RtcError::InvalidArgument;
    }
    if (const Status usable = checkPeerSession(peerSession); !usable) {
        return usable.error();
    }
    auto impl =
        std::make_unique<Impl>(std::move(peerSession), std::move(stream), SessionRole::Answerer, config);
    return std::shared_ptr<RtcSession>(new RtcSession(std::move(impl)));
}

void RtcSession::setCallbacks(RtcSessionCallbacks callbacks) {
    auto shared = std::make_shared<const RtcSessionCallbacks>(std::move(callbacks));
    const std::lock_guard lock(impl_->mutex);
    impl_->callbacks.swap(shared); // The previous handlers are destroyed after the lock is released.
}

void RtcSession::setAudioHandler(std::weak_ptr<IAudioSessionHandler> handler) {
    const std::lock_guard lock(impl_->mutex);
    impl_->audioHandler = std::move(handler);
}

void RtcSession::setVideoHandler(std::weak_ptr<IVideoSessionHandler> handler) {
    const std::lock_guard lock(impl_->mutex);
    impl_->videoHandler = std::move(handler);
}

Status RtcSession::start() {
    return impl_->start(shared_from_this());
}

void RtcSession::close() {
    impl_->close(weak_from_this().lock(), RtcError::None, true);
}

SessionState RtcSession::state() const noexcept {
    const std::lock_guard lock(impl_->mutex);
    return impl_->state;
}

SessionRole RtcSession::role() const noexcept {
    return impl_->role;
}

PeerId RtcSession::localPeerId() const noexcept {
    return impl_->peer->localPeerId();
}

PeerId RtcSession::remotePeerId() const noexcept {
    return impl_->peer->remotePeerId();
}

NegotiatedMedia RtcSession::negotiated() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->negotiated;
}

Status RtcSession::sendAudioFrame(MediaTicks timestamp, std::span<const std::uint8_t> payload) {
    return impl_->sendFrame(weak_from_this().lock(), MediaKind::Audio, timestamp, false, payload);
}

Status RtcSession::sendVideoFrame(MediaTicks timestamp, bool keyFrame,
                                  std::span<const std::uint8_t> payload) {
    return impl_->sendFrame(weak_from_this().lock(), MediaKind::Video, timestamp, keyFrame, payload);
}

Status RtcSession::requestKeyFrame() {
    {
        const std::lock_guard lock(impl_->mutex);
        if (impl_->state == SessionState::Closed) {
            return RtcError::Closed;
        }
        if (impl_->state != SessionState::Connected || !impl_->negotiated.video) {
            return RtcError::InvalidState;
        }
        ++impl_->keyFrameRequestsSent;
    }
    return impl_->sendSignal(detail::encodeKeyFrameRequest());
}

Status RtcSession::setLocalMediaState(const MediaState &state) {
    {
        const std::lock_guard lock(impl_->mutex);
        if (impl_->state == SessionState::Closed) {
            return RtcError::Closed;
        }
        impl_->localMediaState = state;
        if (impl_->state != SessionState::Connected) {
            return {}; // Published when the call connects.
        }
    }
    return impl_->sendSignal(detail::encodeMediaState(state));
}

std::uint32_t RtcSession::targetVideoBitrate() const noexcept {
    return impl_->targetBitrate.load(std::memory_order_relaxed);
}

const std::shared_ptr<MediaClock> &RtcSession::playoutClock() const noexcept {
    return impl_->playoutClock;
}

RtcSessionStats RtcSession::stats() const {
    RtcSessionStats stats;
    {
        const std::lock_guard lock(impl_->mutex);
        stats.state = impl_->state;
        stats.remoteAudioLossRatio = impl_->remoteAudioLoss;
        stats.remoteVideoLossRatio = impl_->remoteVideoLoss;
        stats.bitrateReason = impl_->bitrate.reason();
        stats.keyFrameRequestsSent = impl_->keyFrameRequestsSent;
        stats.keyFrameRequestsReceived = impl_->keyFrameRequestsReceived;
        stats.malformedPackets = impl_->malformedPackets;
    }
    stats.targetVideoBitrateBps = impl_->targetBitrate.load(std::memory_order_relaxed);
    {
        const std::lock_guard lock(impl_->receiveMutex);
        stats.audio = impl_->received[kAudio];
        stats.video = impl_->received[kVideo];
    }
    {
        const std::lock_guard lock(impl_->sendMutex);
        stats.audio.framesSent = impl_->sentFlows[kAudio].framesSent;
        stats.audio.packetsSent = impl_->sentFlows[kAudio].packetsSent;
        stats.audio.bytesSent = impl_->sentFlows[kAudio].bytesSent;
        stats.video.framesSent = impl_->sentFlows[kVideo].framesSent;
        stats.video.packetsSent = impl_->sentFlows[kVideo].packetsSent;
        stats.video.bytesSent = impl_->sentFlows[kVideo].bytesSent;
    }
    stats.link = impl_->peer->metrics();
    return stats;
}

const std::shared_ptr<cytransport::IPeerSession> &RtcSession::peerSession() const noexcept {
    return impl_->peer;
}

} // namespace cyrtc
