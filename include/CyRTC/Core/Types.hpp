#pragma once

/// @file Types.hpp
/// Vocabulary types shared by every CyRTC module: peer identity, media kinds, error codes and the
/// media timebase. Everything here is a value type that depends only on the C++20 standard library
/// and on the CyTransport contract.

#include <CyTransport/Types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace cyrtc {

// ---------------------------------------------------------------------------------------------------
// Types taken from the transport contract
// ---------------------------------------------------------------------------------------------------

/// Identity of a peer, as authenticated by the transport backend.
using PeerId = cytransport::PeerId;

/// Link quality reported by a transport session. Drives the bitrate adaptation.
using LinkMetrics = cytransport::LinkMetrics;

/// How the two endpoints of a transport session reach each other.
using ConnectionMode = cytransport::ConnectionMode;

// ---------------------------------------------------------------------------------------------------
// Protocol constants
// ---------------------------------------------------------------------------------------------------

/// Protocol id of the reliable signalling stream of a call (IPeerSession::openStream).
inline constexpr std::string_view kProtocolId = "cyrtc/1.0";

/// Datagram channel that carries the media packets, unless RtcSessionConfig says otherwise.
inline constexpr std::uint8_t kDefaultDatagramChannel = 0x52; // 'R'

// ---------------------------------------------------------------------------------------------------
// Media kinds
// ---------------------------------------------------------------------------------------------------

enum class MediaKind : std::uint8_t {
    Audio = 0,
    Video = 1,
};

[[nodiscard]] constexpr std::string_view toString(MediaKind kind) noexcept {
    switch (kind) {
    case MediaKind::Audio:
        return "Audio";
    case MediaKind::Video:
        return "Video";
    }
    return "Invalid";
}

// ---------------------------------------------------------------------------------------------------
// Media timebase
// ---------------------------------------------------------------------------------------------------

/// Monotonic clock every CyRTC deadline and arrival time is expressed in.
using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

/// Rate of the media timebase, in ticks per second. Audio and video timestamps share this single
/// timebase, which is what lets a receiver line up the two without any extra report: one tick is one
/// audio sample at 48 kHz, and 20.8 microseconds of video.
inline constexpr std::uint32_t kMediaClockRate = 48000;

/// A position on a sender's media timeline, in ticks of kMediaClockRate. On the wire a timestamp is
/// truncated to 32 bits; inside the library it is always the unwrapped 64-bit value.
using MediaTicks = std::int64_t;

/// Exact for multiples of 125 microseconds, rounded towards zero otherwise.
[[nodiscard]] constexpr MediaTicks microsToTicks(std::int64_t microseconds) noexcept {
    return microseconds * 6 / 125; // 48000 / 1'000'000
}

[[nodiscard]] constexpr std::int64_t ticksToMicros(MediaTicks ticks) noexcept {
    return ticks * 125 / 6;
}

[[nodiscard]] constexpr MediaTicks millisToTicks(std::int64_t milliseconds) noexcept {
    return milliseconds * (kMediaClockRate / 1000);
}

// ---------------------------------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------------------------------

/// Error codes for operational failures: operations return a Result (see Result.hpp), and
/// asynchronous outcomes are passed to a callback. Operations that allocate standard containers
/// may additionally throw std::bad_alloc; application callbacks must not throw.
enum class RtcError : std::uint8_t {
    None = 0,          ///< Success. As a close reason: graceful, intentional close.
    InvalidArgument,   ///< An argument is malformed or out of range.
    InvalidState,      ///< The object is not in a state that allows the operation.
    NotSupported,      ///< The feature was not built in, or the platform does not provide it.
    NoCommonCodec,     ///< The two peers share no audio codec and no video codec.
    NegotiationFailed, ///< The signalling exchange was malformed, refused or interrupted.
    TransportFailure,  ///< The transport session or the signalling stream failed.
    Closed,            ///< The call, the session or the stream is closed.
    Timeout,           ///< The operation did not complete in time.
    BufferFull,        ///< Backpressure: nothing was accepted. Retry later.
    MessageTooLarge,   ///< The payload cannot fit the datagrams of the session.
    MalformedPacket,   ///< A received packet or message could not be parsed.
    CodecFailure,      ///< An encoder or a decoder reported an error.
    DeviceFailure,     ///< An audio device could not be opened or stopped working.
    CaptureFailure,    ///< A video capture source could not be opened or stopped working.
    OutOfMemory,       ///< An allocation failed.
    InternalError,     ///< Unexpected failure inside the library.
};

[[nodiscard]] constexpr std::string_view toString(RtcError error) noexcept {
    switch (error) {
    case RtcError::None:
        return "None";
    case RtcError::InvalidArgument:
        return "InvalidArgument";
    case RtcError::InvalidState:
        return "InvalidState";
    case RtcError::NotSupported:
        return "NotSupported";
    case RtcError::NoCommonCodec:
        return "NoCommonCodec";
    case RtcError::NegotiationFailed:
        return "NegotiationFailed";
    case RtcError::TransportFailure:
        return "TransportFailure";
    case RtcError::Closed:
        return "Closed";
    case RtcError::Timeout:
        return "Timeout";
    case RtcError::BufferFull:
        return "BufferFull";
    case RtcError::MessageTooLarge:
        return "MessageTooLarge";
    case RtcError::MalformedPacket:
        return "MalformedPacket";
    case RtcError::CodecFailure:
        return "CodecFailure";
    case RtcError::DeviceFailure:
        return "DeviceFailure";
    case RtcError::CaptureFailure:
        return "CaptureFailure";
    case RtcError::OutOfMemory:
        return "OutOfMemory";
    case RtcError::InternalError:
        return "InternalError";
    }
    return "Invalid";
}

/// Maps a transport error onto the CyRTC error domain.
[[nodiscard]] constexpr RtcError fromTransportError(cytransport::TransportError error) noexcept {
    using cytransport::TransportError;
    switch (error) {
    case TransportError::None:
        return RtcError::None;
    case TransportError::Disconnected:
    case TransportError::StreamClosed:
    case TransportError::StreamReset:
    case TransportError::ShuttingDown:
        return RtcError::Closed;
    case TransportError::Timeout:
        return RtcError::Timeout;
    case TransportError::BufferFull:
        return RtcError::BufferFull;
    case TransportError::NotSupported:
    case TransportError::ProtocolNotSupported:
        return RtcError::NotSupported;
    case TransportError::InvalidArgument:
        return RtcError::InvalidArgument;
    case TransportError::MessageTooLarge:
        return RtcError::MessageTooLarge;
    case TransportError::PeerUnreachable:
    case TransportError::AuthenticationFailed:
    case TransportError::AlreadyExists:
    case TransportError::InternalError:
        return RtcError::TransportFailure;
    }
    return RtcError::TransportFailure;
}

} // namespace cyrtc
