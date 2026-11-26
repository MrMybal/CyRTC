#pragma once
#include <CyRTC/Audio/AudioPipeline.hpp>
#include <memory>

namespace cyrtc::detail {
/// Control-thread wrapper: OS and CyAudioCore objects never enter the installed headers.
class AudioDeviceBridge {
public:
    AudioDeviceBridge();
    ~AudioDeviceBridge();
    Status start(AudioPipeline &pipeline, const AudioPipelineConfig &config);
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace cyrtc::detail
