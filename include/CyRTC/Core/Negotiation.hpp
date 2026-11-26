#pragma once

/// @file Negotiation.hpp
/// What two peers agree on before media flows: one audio codec, one video codec, and the limits of
/// each stream.
///
/// The exchange is a single round trip on the signalling stream. The calling side sends everything
/// it can do (MediaCapabilities, in order of preference); the answering side picks, for each kind,
/// the first offered codec it also supports and the tightest of the two sides' limits
/// (negotiate()), and sends the result back. Both directions of a call use the same parameters.

#include <CyRTC/Core/Types.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cyrtc {

/// One audio codec a peer can send and receive.
struct AudioCapability {
    std::string codec;                 ///< Wire name, for example "opus".
    std::uint32_t sampleRate{48000};
    std::uint8_t channels{1};
    std::uint16_t frameDurationMs{20};
    std::uint32_t maxBitrateBps{64000};

    friend bool operator==(const AudioCapability &, const AudioCapability &) = default;
};

/// One video codec a peer can send and receive, with the largest stream it accepts.
struct VideoCapability {
    std::string codec;                 ///< Wire name, for example "h264".
    std::uint16_t maxWidth{1280};
    std::uint16_t maxHeight{720};
    std::uint8_t maxFramesPerSecond{30};
    std::uint32_t maxBitrateBps{2'500'000};

    friend bool operator==(const VideoCapability &, const VideoCapability &) = default;
};

/// Everything one side of a call can do, most preferred codec first.
struct MediaCapabilities {
    std::vector<AudioCapability> audio;
    std::vector<VideoCapability> video;

    friend bool operator==(const MediaCapabilities &, const MediaCapabilities &) = default;
};

/// The audio stream both sides agreed on.
struct AudioStreamParameters {
    std::string codec;
    std::uint8_t payloadType{0};       ///< Index of the codec in the offer; tags the packets.
    std::uint32_t sampleRate{48000};
    std::uint8_t channels{1};
    std::uint16_t frameDurationMs{20};
    std::uint32_t maxBitrateBps{64000};

    friend bool operator==(const AudioStreamParameters &, const AudioStreamParameters &) = default;
};

/// The video stream both sides agreed on. A sender never exceeds these limits; it may send less
/// (smaller pictures, lower frame rate, lower bitrate) at any time without telling the receiver.
struct VideoStreamParameters {
    std::string codec;
    std::uint8_t payloadType{0};       ///< Index of the codec in the offer; tags the packets.
    std::uint16_t maxWidth{1280};
    std::uint16_t maxHeight{720};
    std::uint8_t maxFramesPerSecond{30};
    std::uint32_t maxBitrateBps{2'500'000};

    friend bool operator==(const VideoStreamParameters &, const VideoStreamParameters &) = default;
};

/// Outcome of a negotiation. A kind without a common codec is simply absent; a call needs at least
/// one of the two.
struct NegotiatedMedia {
    std::optional<AudioStreamParameters> audio;
    std::optional<VideoStreamParameters> video;

    [[nodiscard]] bool empty() const noexcept { return !audio && !video; }

    friend bool operator==(const NegotiatedMedia &, const NegotiatedMedia &) = default;
};

/// Chooses the parameters of a call. Run by the answering side.
///
/// For each kind: the first codec of `offered` that `local` also lists (same name; for audio, also
/// the same sample rate and channel count), with the smaller of the two sides' limits. The payload
/// type is the index of the codec in `offered`.
[[nodiscard]] NegotiatedMedia negotiate(const MediaCapabilities &offered, const MediaCapabilities &local);

} // namespace cyrtc
