#include "AudioDeviceBridge.hpp"
#include <cyaudio/io/AudioDevice.h>
#include <algorithm>

namespace cyrtc::detail {
struct AudioDeviceBridge::Impl {
    cyaudio::AudioDeviceContext context;
    cyaudio::AudioDevice device;
    static cyaudio::Status callback(void *user, cyaudio::AudioBlock<const float> input,
                                    cyaudio::AudioBlock<float> output, std::uint64_t) noexcept {
        for (std::size_t ch = 0; ch < output.channels(); ++ch)
            std::fill(output.channel(ch).begin(), output.channel(ch).end(), 0.0F);
        static_cast<AudioPipeline *>(user)->processAudio(input, output);
        return cyaudio::Status::ok;
    }
};
AudioDeviceBridge::AudioDeviceBridge() : impl_(std::make_unique<Impl>()) {}
AudioDeviceBridge::~AudioDeviceBridge() {
    stop();
}
Status AudioDeviceBridge::start(AudioPipeline &pipeline, const AudioPipelineConfig &config) {
    if (impl_->context.prepare() != cyaudio::Status::ok)
        return RtcError::DeviceFailure;
    cyaudio::AudioDeviceConfig deviceConfig;
    deviceConfig.sampleRate = 48000;
    deviceConfig.periodFrames = 480;
    deviceConfig.maxCallbackFrames = 1920;
    deviceConfig.inputChannels = 1;
    deviceConfig.outputChannels = 2;
    deviceConfig.inputId = config.inputDeviceId;
    deviceConfig.outputId = config.outputDeviceId;
    if (impl_->device.open(impl_->context, deviceConfig, &Impl::callback, &pipeline) != cyaudio::Status::ok)
        return RtcError::DeviceFailure;
    if (impl_->device.sampleRate() != 48000 || impl_->device.start() != cyaudio::Status::ok) {
        impl_->device.close();
        return RtcError::DeviceFailure;
    }
    return {};
}
void AudioDeviceBridge::stop() {
    impl_->device.close();
}
} // namespace cyrtc::detail
