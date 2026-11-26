#pragma once

/// @file RtcSession.hpp
/// One call with one remote peer, on top of a CyTransport session.
///
/// An RtcSession does three things:
///
/// 1. It negotiates the call on a dedicated reliable stream ("cyrtc/1.0"): codecs, resolution,
///    frame rate, bitrate limits.
/// 2. It carries encoded audio and video frames in unreliable datagrams: light RTP-like header,
///    fragmentation that respects IPeerSession::maxDatagramSize(), reassembly, loss accounting.
/// 3. It watches the link (LinkMetrics and the reports of the remote peer) and adapts the video
///    bitrate, for instance cutting it when the session is relayed or packets get lost.
///
/// It does not touch a microphone, a camera or a codec. Those live in the pipelines
/// (CyRTC::Audio, CyRTC::Video), which plug into a session through the two handler interfaces
/// below. An application that brings its own media stack implements the handlers itself.
///
/// @code
/// // Calling side.
/// auto call = cyrtc::RtcSession::offer(peerSession).value();
/// audio->attach(call);                       // AudioPipeline
/// video->attach(call);                       // VideoPipeline
/// call->start();
///
/// // Answering side: the application registered a handler for cyrtc::kProtocolId.
/// backend->registerProtocolHandler(std::string(cyrtc::kProtocolId),
///     [&](const auto &peerSession, const auto &stream) {
///         auto call = cyrtc::RtcSession::answer(peerSession, stream).value();
///         audio->attach(call);
///         video->attach(call);
///         call->start();
///         keepAlive(call);
///     });
/// @endcode

#include <CyRTC/Core/BitrateController.hpp>
#include <CyRTC/Core/MediaClock.hpp>
#include <CyRTC/Core/Negotiation.hpp>
#include <CyRTC/Core/Packetizer.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>

#include <CyTransport/IPeerSession.hpp>
#include <CyTransport/IStream.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace cyrtc {

class RtcSession;

// ---------------------------------------------------------------------------------------------------
// Media handlers: how the pipelines plug into a session
// ---------------------------------------------------------------------------------------------------

/// One encoded audio frame received from the remote peer.
struct ReceivedAudioFrame {
    std::int64_t frameNumber{0};        ///< Unwrapped: consecutive frames differ by 1.
    MediaTicks timestamp{0};            ///< Unwrapped, on the remote peer's media timeline.
    std::uint8_t payloadType{0};
    std::span<const std::uint8_t> payload; ///< Valid until the handler returns.
    TimePoint arrival{};
};

/// One complete (reassembled) encoded video frame received from the remote peer.
struct ReceivedVideoFrame {
    std::int64_t frameNumber{0};
    MediaTicks timestamp{0};
    std::uint8_t payloadType{0};
    bool keyFrame{false};
    std::span<const std::uint8_t> payload; ///< Valid until the handler returns.
    TimePoint arrival{};
};

/// The audio side of a call, as seen by a session. Implemented by AudioPipeline.
///
/// Threading: audioCapabilities() runs on the thread that calls RtcSession::start(). The other
/// methods run on the transport's backend thread for the session, serialized with each other; they
/// must not block.
class IAudioSessionHandler {
public:
    virtual ~IAudioSessionHandler() = default;

    /// The codecs this endpoint can use, most preferred first.
    [[nodiscard]] virtual std::vector<AudioCapability> audioCapabilities() = 0;

    /// The call is established with these audio parameters. Not called when the peers share no
    /// audio codec.
    virtual void onAudioNegotiated(const std::shared_ptr<RtcSession> &session,
                                   const AudioStreamParameters &parameters) = 0;

    /// An audio frame arrived.
    virtual void onAudioFrame(const std::shared_ptr<RtcSession> &session, const ReceivedAudioFrame &frame) = 0;

    /// The call ended. No other method is called for this session afterwards.
    virtual void onSessionClosed(const std::shared_ptr<RtcSession> &session) = 0;
};

/// The video side of a call, as seen by a session. Implemented by VideoPipeline.
///
/// Threading: videoCapabilities() runs on the thread that calls RtcSession::start().
/// onTargetBitrateChanged() runs on the thread that calls RtcSession::sendVideoFrame(). The other
/// methods run on the transport's backend thread for the session, serialized with each other; they
/// must not block.
class IVideoSessionHandler {
public:
    virtual ~IVideoSessionHandler() = default;

    /// The codecs this endpoint can use, most preferred first.
    [[nodiscard]] virtual std::vector<VideoCapability> videoCapabilities() = 0;

    /// The call is established with these video parameters. Not called when the peers share no
    /// video codec.
    virtual void onVideoNegotiated(const std::shared_ptr<RtcSession> &session,
                                   const VideoStreamParameters &parameters) = 0;

    /// A complete video frame arrived.
    virtual void onVideoFrame(const std::shared_ptr<RtcSession> &session, const ReceivedVideoFrame &frame) = 0;

    /// The remote peer cannot decode any more and asks for a key frame.
    virtual void onKeyFrameRequested(const std::shared_ptr<RtcSession> &session) = 0;

    /// The bitrate the encoder should aim for changed.
    virtual void onTargetBitrateChanged(const std::shared_ptr<RtcSession> &session, std::uint32_t bitrateBps) = 0;

    /// The call ended. No other method is called for this session afterwards.
    virtual void onSessionClosed(const std::shared_ptr<RtcSession> &session) = 0;
};

// ---------------------------------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------------------------------

enum class SessionState : std::uint8_t {
    New = 0,     ///< Created, start() not called yet.
    Negotiating, ///< Offer sent, or waiting for the offer.
    Connected,   ///< Parameters agreed: media may flow.
    Closed,      ///< Ended, by either side or by a failure. Final.
};

[[nodiscard]] constexpr std::string_view toString(SessionState state) noexcept {
    switch (state) {
    case SessionState::New:
        return "New";
    case SessionState::Negotiating:
        return "Negotiating";
    case SessionState::Connected:
        return "Connected";
    case SessionState::Closed:
        return "Closed";
    }
    return "Invalid";
}

enum class SessionRole : std::uint8_t {
    Offerer = 0, ///< Opened the signalling stream and proposed the capabilities.
    Answerer,    ///< Accepted the stream and chose the parameters.
};

/// What a peer tells the other about its own sources, for the user interface of the other side
/// ("muted", "camera off"). Informative: it does not change what the session accepts.
struct MediaState {
    bool audioMuted{false};
    bool videoEnabled{true};

    friend bool operator==(const MediaState &, const MediaState &) = default;
};

struct RtcSessionConfig {
    /// Datagram channel of the media packets. Both peers must use the same value; change it only
    /// when another library of the application already uses the default on the same session.
    std::uint8_t datagramChannel{kDefaultDatagramChannel};

    /// Video bitrate adaptation. The range is narrowed by the negotiated maximum.
    BitrateControllerConfig bitrate{};

    /// How often the link is sampled and the video bitrate re-evaluated.
    std::chrono::milliseconds bitrateUpdateInterval{500};

    /// How often a receiver report is sent to the remote peer.
    std::chrono::milliseconds feedbackInterval{1000};

    /// Reassembly of fragmented frames.
    FrameAssemblerConfig assembler{};
};

/// Event handlers of a session. Any member may be left empty.
///
/// Threading: they run on the transport's backend thread for the session (see
/// cytransport::StreamCallbacks), or, for a state change caused by a local call such as close(), on
/// the calling thread. They are never invoked while the session holds an internal lock, so they may
/// call back into the session. They must not block.
struct RtcSessionCallbacks {
    /// The state changed. `reason` is None for the normal path (negotiation succeeded, either side
    /// hung up) and tells why the call failed otherwise.
    std::function<void(SessionState state, RtcError reason)> onStateChanged;

    /// The negotiation succeeded. Invoked just before onStateChanged(Connected).
    std::function<void(const NegotiatedMedia &media)> onNegotiated;

    /// The remote peer muted its microphone or turned its camera on or off.
    std::function<void(const MediaState &state)> onRemoteMediaState;
};

/// Counters of one media kind.
struct MediaFlowStats {
    std::uint64_t framesSent{0};
    std::uint64_t packetsSent{0};
    std::uint64_t bytesSent{0};        ///< Payload and packet headers.
    std::uint64_t framesReceived{0};   ///< Complete frames handed to the handler.
    std::uint64_t packetsReceived{0};
    std::uint64_t bytesReceived{0};
    std::uint64_t packetsLost{0};      ///< Gaps in the received sequence numbers.
    std::uint64_t framesDropped{0};    ///< Received incomplete and given up.
    float lossRatio{0.0F};             ///< Loss over the last feedback interval, as received here.
};

struct RtcSessionStats {
    SessionState state{SessionState::New};
    MediaFlowStats audio;
    MediaFlowStats video;

    /// Loss of what this side sends, as last reported by the remote peer.
    float remoteAudioLossRatio{0.0F};
    float remoteVideoLossRatio{0.0F};

    std::uint32_t targetVideoBitrateBps{0};
    BitrateReason bitrateReason{BitrateReason::Initial};

    std::uint64_t keyFrameRequestsSent{0};
    std::uint64_t keyFrameRequestsReceived{0};
    std::uint64_t malformedPackets{0};

    /// The link as last sampled from the transport.
    LinkMetrics link{};
};

/// One call with one remote peer.
///
/// Thread-safety: every method may be called concurrently from any thread, including from inside a
/// callback or a handler.
///
/// Ownership: sessions are handed out as std::shared_ptr and must stay owned by the application for
/// as long as the call lasts: the transport only refers to a session weakly. Destroying the last
/// reference closes the call. The session keeps the IPeerSession alive but never closes it: the
/// transport session belongs to the application and may be shared with other libraries.
class RtcSession : public std::enable_shared_from_this<RtcSession> {
public:
    /// Creates the calling side of a call on `peerSession`. Nothing is sent before start().
    ///
    /// @return the session, or InvalidArgument when `peerSession` is null, Closed when it is not
    ///         connected, NotSupported when it cannot carry datagrams.
    [[nodiscard]] static Result<std::shared_ptr<RtcSession>>
    offer(std::shared_ptr<cytransport::IPeerSession> peerSession, const RtcSessionConfig &config = {});

    /// Creates the answering side of a call from a "cyrtc/1.0" stream the remote peer opened,
    /// typically inside the cytransport::ProtocolHandler registered for kProtocolId. The stream is
    /// left untouched until start(): the transport buffers what arrives in the meantime.
    ///
    /// @return the session, or InvalidArgument when an argument is null or the stream speaks
    ///         another protocol, Closed, NotSupported as for offer().
    [[nodiscard]] static Result<std::shared_ptr<RtcSession>>
    answer(std::shared_ptr<cytransport::IPeerSession> peerSession, std::shared_ptr<cytransport::IStream> stream,
           const RtcSessionConfig &config = {});

    ~RtcSession();

    RtcSession(const RtcSession &) = delete;
    RtcSession &operator=(const RtcSession &) = delete;

    /// Installs or replaces the event handlers. Set them before start() to miss nothing.
    void setCallbacks(RtcSessionCallbacks callbacks);

    /// Plugs the audio or video side of the call. The session refers to a handler weakly. Must be
    /// called before start(): the capabilities of the handlers are what gets negotiated. A pipeline
    /// does this for you in attach().
    void setAudioHandler(std::weak_ptr<IAudioSessionHandler> handler);
    void setVideoHandler(std::weak_ptr<IVideoSessionHandler> handler);

    /// Starts the negotiation: the offerer opens the signalling stream and sends its capabilities,
    /// the answerer starts reading the stream it was given.
    ///
    /// @return success, or InvalidState when already started, NoCommonCodec when no handler offers
    ///         any codec, or the transport's reason when the stream cannot be opened.
    Status start();

    /// Ends the call: tells the remote peer, closes the signalling stream, stops receiving
    /// datagrams and notifies the handlers. Idempotent. The transport session stays open.
    void close();

    [[nodiscard]] SessionState state() const noexcept;
    [[nodiscard]] SessionRole role() const noexcept;
    [[nodiscard]] PeerId localPeerId() const noexcept;
    [[nodiscard]] PeerId remotePeerId() const noexcept;

    /// The agreed parameters. Empty until the session is Connected.
    [[nodiscard]] NegotiatedMedia negotiated() const;

    // --- Media ---------------------------------------------------------------------------------

    /// Sends one encoded audio frame.
    ///
    /// @param timestamp Media time of the first sample of the frame, on the local sender clock.
    /// @return success (the datagrams were handed to the link, not necessarily delivered),
    ///         or InvalidState when the session is not Connected or negotiated no audio,
    ///         MessageTooLarge, Closed, TransportFailure.
    Status sendAudioFrame(MediaTicks timestamp, std::span<const std::uint8_t> payload);

    /// Sends one encoded video frame, fragmented to fit the datagrams of the session. Also the
    /// moment the session samples the link and, if the target bitrate changed, tells the video
    /// handler before returning.
    ///
    /// @param timestamp Media time the frame was captured at, on the local sender clock.
    /// @return as sendAudioFrame().
    Status sendVideoFrame(MediaTicks timestamp, bool keyFrame, std::span<const std::uint8_t> payload);

    /// Asks the remote peer for a video key frame (picture loss indication). Reliable: sent on the
    /// signalling stream.
    Status requestKeyFrame();

    /// Publishes the state of the local sources to the remote peer.
    Status setLocalMediaState(const MediaState &state);

    /// The bitrate the video encoder should aim for, in bits per second. 0 before the negotiation.
    [[nodiscard]] std::uint32_t targetVideoBitrate() const noexcept;

    /// The playout clock of the remote peer: its media timeline mapped onto the local clock. The
    /// audio pipeline anchors it on what it plays; the video pipeline reads it to stay in step.
    [[nodiscard]] const std::shared_ptr<MediaClock> &playoutClock() const noexcept;

    // --- Observation ---------------------------------------------------------------------------

    [[nodiscard]] RtcSessionStats stats() const;

    /// The transport session the call runs on.
    [[nodiscard]] const std::shared_ptr<cytransport::IPeerSession> &peerSession() const noexcept;

private:
    struct Impl;
    explicit RtcSession(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
};

} // namespace cyrtc
