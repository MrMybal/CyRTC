#include <CyRTC/Core/Negotiation.hpp>

#include <algorithm>

namespace cyrtc {

NegotiatedMedia negotiate(const MediaCapabilities &offered, const MediaCapabilities &local) {
    NegotiatedMedia result;

    // The offer is walked in its own order, so the calling side's preference wins among the codecs
    // both sides have.
    for (std::size_t index = 0; index < offered.audio.size() && index <= 0xFF && !result.audio; ++index) {
        const AudioCapability &theirs = offered.audio[index];
        for (const AudioCapability &ours : local.audio) {
            if (ours.codec == theirs.codec && ours.sampleRate == theirs.sampleRate &&
                ours.channels == theirs.channels && ours.frameDurationMs == theirs.frameDurationMs) {
                AudioStreamParameters audio;
                audio.codec = theirs.codec;
                audio.payloadType = static_cast<std::uint8_t>(index);
                audio.sampleRate = theirs.sampleRate;
                audio.channels = theirs.channels;
                audio.frameDurationMs = theirs.frameDurationMs;
                audio.maxBitrateBps = std::min(ours.maxBitrateBps, theirs.maxBitrateBps);
                result.audio = std::move(audio);
                break;
            }
        }
    }

    for (std::size_t index = 0; index < offered.video.size() && index <= 0xFF && !result.video; ++index) {
        const VideoCapability &theirs = offered.video[index];
        for (const VideoCapability &ours : local.video) {
            if (ours.codec == theirs.codec) {
                VideoStreamParameters video;
                video.codec = theirs.codec;
                video.payloadType = static_cast<std::uint8_t>(index);
                video.maxWidth = std::min(ours.maxWidth, theirs.maxWidth);
                video.maxHeight = std::min(ours.maxHeight, theirs.maxHeight);
                video.maxFramesPerSecond = std::min(ours.maxFramesPerSecond, theirs.maxFramesPerSecond);
                video.maxBitrateBps = std::min(ours.maxBitrateBps, theirs.maxBitrateBps);
                if (video.maxWidth != 0 && video.maxHeight != 0 && video.maxFramesPerSecond != 0) {
                    result.video = std::move(video);
                }
                break;
            }
        }
    }

    return result;
}

} // namespace cyrtc
