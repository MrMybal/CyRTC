#include "Core/Signalling.hpp"

#include "Core/ByteIo.hpp"

#include <algorithm>
#include <utility>

namespace cyrtc::detail {

namespace {

constexpr std::size_t kFrameHeaderSize = 3;
/// Lists longer than this are not something a peer of this version would send.
constexpr std::size_t kMaxCapabilities = 32;

/// Wraps a body in the stream framing.
[[nodiscard]] SignalBytes frame(SignalType type, const std::vector<std::uint8_t> &body) {
    SignalBytes message;
    message.reserve(kFrameHeaderSize + body.size());
    ByteWriter writer(message);
    writer.u8(static_cast<std::uint8_t>(type));
    writer.u16(static_cast<std::uint16_t>(std::min<std::size_t>(body.size(), 0xFFFF)));
    message.insert(message.end(), body.begin(), body.begin() + static_cast<std::ptrdiff_t>(
                                                                   std::min<std::size_t>(body.size(), 0xFFFF)));
    return message;
}

void writeAudio(ByteWriter &writer, std::string_view codec, std::uint32_t sampleRate, std::uint8_t channels,
                std::uint16_t frameDurationMs, std::uint32_t maxBitrateBps) {
    writer.string8(codec);
    writer.u32(sampleRate);
    writer.u8(channels);
    writer.u16(frameDurationMs);
    writer.u32(maxBitrateBps);
}

void writeVideo(ByteWriter &writer, std::string_view codec, std::uint16_t maxWidth, std::uint16_t maxHeight,
                std::uint8_t maxFramesPerSecond, std::uint32_t maxBitrateBps) {
    writer.string8(codec);
    writer.u16(maxWidth);
    writer.u16(maxHeight);
    writer.u8(maxFramesPerSecond);
    writer.u32(maxBitrateBps);
}

} // namespace

SignalBytes encodeOffer(const MediaCapabilities &capabilities) {
    std::vector<std::uint8_t> body;
    ByteWriter writer(body);
    writer.u8(kSignallingVersion);

    const std::size_t audioCount = std::min(capabilities.audio.size(), kMaxCapabilities);
    writer.u8(static_cast<std::uint8_t>(audioCount));
    for (std::size_t i = 0; i < audioCount; ++i) {
        const AudioCapability &audio = capabilities.audio[i];
        writeAudio(writer, audio.codec, audio.sampleRate, audio.channels, audio.frameDurationMs, audio.maxBitrateBps);
    }

    const std::size_t videoCount = std::min(capabilities.video.size(), kMaxCapabilities);
    writer.u8(static_cast<std::uint8_t>(videoCount));
    for (std::size_t i = 0; i < videoCount; ++i) {
        const VideoCapability &video = capabilities.video[i];
        writeVideo(writer, video.codec, video.maxWidth, video.maxHeight, video.maxFramesPerSecond,
                   video.maxBitrateBps);
    }
    return frame(SignalType::Offer, body);
}

Result<MediaCapabilities> decodeOffer(std::span<const std::uint8_t> body) {
    ByteReader reader(body);
    if (reader.u8() != kSignallingVersion) {
        return RtcError::NegotiationFailed;
    }
    MediaCapabilities capabilities;

    const std::size_t audioCount = reader.u8();
    if (audioCount > kMaxCapabilities) {
        return RtcError::MalformedPacket;
    }
    for (std::size_t i = 0; i < audioCount && reader.ok(); ++i) {
        AudioCapability audio;
        audio.codec = reader.string8();
        audio.sampleRate = reader.u32();
        audio.channels = reader.u8();
        audio.frameDurationMs = reader.u16();
        audio.maxBitrateBps = reader.u32();
        capabilities.audio.push_back(std::move(audio));
    }

    const std::size_t videoCount = reader.u8();
    if (videoCount > kMaxCapabilities) {
        return RtcError::MalformedPacket;
    }
    for (std::size_t i = 0; i < videoCount && reader.ok(); ++i) {
        VideoCapability video;
        video.codec = reader.string8();
        video.maxWidth = reader.u16();
        video.maxHeight = reader.u16();
        video.maxFramesPerSecond = reader.u8();
        video.maxBitrateBps = reader.u32();
        capabilities.video.push_back(std::move(video));
    }

    if (!reader.ok()) {
        return RtcError::MalformedPacket;
    }
    return capabilities;
}

SignalBytes encodeAnswer(RtcError status, const NegotiatedMedia &media) {
    std::vector<std::uint8_t> body;
    ByteWriter writer(body);
    writer.u8(static_cast<std::uint8_t>(status));
    writer.u8(static_cast<std::uint8_t>((media.audio ? 0x01 : 0x00) | (media.video ? 0x02 : 0x00)));
    if (media.audio) {
        writer.u8(media.audio->payloadType);
        writeAudio(writer, media.audio->codec, media.audio->sampleRate, media.audio->channels,
                   media.audio->frameDurationMs, media.audio->maxBitrateBps);
    }
    if (media.video) {
        writer.u8(media.video->payloadType);
        writeVideo(writer, media.video->codec, media.video->maxWidth, media.video->maxHeight,
                   media.video->maxFramesPerSecond, media.video->maxBitrateBps);
    }
    return frame(SignalType::Answer, body);
}

Result<Answer> decodeAnswer(std::span<const std::uint8_t> body) {
    ByteReader reader(body);
    Answer answer;
    answer.status = static_cast<RtcError>(reader.u8());
    const std::uint8_t present = reader.u8();
    if ((present & 0x01) != 0) {
        AudioStreamParameters audio;
        audio.payloadType = reader.u8();
        audio.codec = reader.string8();
        audio.sampleRate = reader.u32();
        audio.channels = reader.u8();
        audio.frameDurationMs = reader.u16();
        audio.maxBitrateBps = reader.u32();
        answer.media.audio = std::move(audio);
    }
    if ((present & 0x02) != 0) {
        VideoStreamParameters video;
        video.payloadType = reader.u8();
        video.codec = reader.string8();
        video.maxWidth = reader.u16();
        video.maxHeight = reader.u16();
        video.maxFramesPerSecond = reader.u8();
        video.maxBitrateBps = reader.u32();
        answer.media.video = std::move(video);
    }
    if (!reader.ok()) {
        return RtcError::MalformedPacket;
    }
    return answer;
}

SignalBytes encodeKeyFrameRequest() {
    return frame(SignalType::KeyFrameRequest, {});
}

SignalBytes encodeMediaState(const MediaState &state) {
    const std::vector<std::uint8_t> body{
        static_cast<std::uint8_t>((state.audioMuted ? 0x01 : 0x00) | (state.videoEnabled ? 0x02 : 0x00))};
    return frame(SignalType::MediaState, body);
}

Result<MediaState> decodeMediaState(std::span<const std::uint8_t> body) {
    if (body.empty()) {
        return RtcError::MalformedPacket;
    }
    MediaState state;
    state.audioMuted = (body[0] & 0x01) != 0;
    state.videoEnabled = (body[0] & 0x02) != 0;
    return state;
}

SignalBytes encodeBye(RtcError reason) {
    const std::vector<std::uint8_t> body{static_cast<std::uint8_t>(reason)};
    return frame(SignalType::Bye, body);
}

RtcError decodeBye(std::span<const std::uint8_t> body) noexcept {
    return body.empty() ? RtcError::None : static_cast<RtcError>(body[0]);
}

void SignalParser::feed(std::span<const std::uint8_t> data) {
    // Compact first: what next() already handed out is no longer referenced once feed() is called.
    if (consumed_ != 0) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(consumed_));
        consumed_ = 0;
    }
    buffer_.insert(buffer_.end(), data.begin(), data.end());
}

bool SignalParser::next(std::uint8_t &type, std::span<const std::uint8_t> &body) {
    const std::size_t available = buffer_.size() - consumed_;
    if (available < kFrameHeaderSize) {
        return false;
    }
    const std::uint8_t *head = buffer_.data() + consumed_;
    const std::size_t length = getU16(head + 1);
    if (available < kFrameHeaderSize + length) {
        return false;
    }
    type = head[0];
    body = std::span<const std::uint8_t>(head + kFrameHeaderSize, length);
    consumed_ += kFrameHeaderSize + length;
    return true;
}

} // namespace cyrtc::detail
