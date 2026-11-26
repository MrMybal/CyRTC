#pragma once

/// @file Signalling.hpp
/// The messages of the "cyrtc/1.0" signalling stream.
///
/// The stream is a sequence of messages, each framed as:
///
///   u8 type | u16 length (big-endian) | `length` bytes of body
///
/// Offer            body: u8 version, audio capability list, video capability list
/// Answer           body: u8 status (RtcError; 0 = accepted), u8 present (bit 0 audio, bit 1 video),
///                        audio parameters if present, video parameters if present
/// KeyFrameRequest  body: empty
/// MediaState       body: u8 flags (bit 0 audio muted, bit 1 video enabled)
/// Bye              body: u8 reason (RtcError)
///
/// Unknown message types are skipped, so that a later minor version can add some.

#include <CyRTC/Core/Negotiation.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/RtcSession.hpp>
#include <CyRTC/Core/Types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace cyrtc::detail {

inline constexpr std::uint8_t kSignallingVersion = 1;

enum class SignalType : std::uint8_t {
    Offer = 1,
    Answer = 2,
    KeyFrameRequest = 3,
    MediaState = 4,
    Bye = 5,
};

/// A framed message, ready to be written to the stream.
using SignalBytes = std::vector<std::uint8_t>;

[[nodiscard]] SignalBytes encodeOffer(const MediaCapabilities &capabilities);
[[nodiscard]] SignalBytes encodeAnswer(RtcError status, const NegotiatedMedia &media);
[[nodiscard]] SignalBytes encodeKeyFrameRequest();
[[nodiscard]] SignalBytes encodeMediaState(const MediaState &state);
[[nodiscard]] SignalBytes encodeBye(RtcError reason);

/// Decoders work on the body of a message, without its framing.
[[nodiscard]] Result<MediaCapabilities> decodeOffer(std::span<const std::uint8_t> body);

struct Answer {
    RtcError status{RtcError::None};
    NegotiatedMedia media;
};
[[nodiscard]] Result<Answer> decodeAnswer(std::span<const std::uint8_t> body);
[[nodiscard]] Result<MediaState> decodeMediaState(std::span<const std::uint8_t> body);
[[nodiscard]] RtcError decodeBye(std::span<const std::uint8_t> body) noexcept;

/// Cuts the byte stream back into messages. Chunk boundaries of the transport carry no meaning.
class SignalParser {
public:
    /// Appends received bytes.
    void feed(std::span<const std::uint8_t> data);

    /// Extracts the next complete message.
    /// @param type Receives the raw type byte (it may be one this version does not know).
    /// @param body Receives the body; valid until the next call to feed() or next().
    /// @return false when no complete message is buffered.
    [[nodiscard]] bool next(std::uint8_t &type, std::span<const std::uint8_t> &body);

private:
    std::vector<std::uint8_t> buffer_;
    std::size_t consumed_{0};
};

} // namespace cyrtc::detail
