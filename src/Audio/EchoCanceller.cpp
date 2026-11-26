#include <CyRTC/Audio/EchoCanceller.hpp>

#include <algorithm>
#include <cmath>
#include <vector>
#if CYRTC_HAVE_SPEEXDSP
#    include <speex/speex_echo.h>
#endif

namespace cyrtc {
struct EchoCanceller::Impl {
    EchoCancellerConfig config;
    EchoCancellerStats stats;
    bool prepared{false};
    std::vector<float> delay;
    std::size_t delayPosition{0};
#if CYRTC_HAVE_SPEEXDSP
    SpeexEchoState *state{nullptr};
    std::vector<spx_int16_t> render, capture, output;
    ~Impl() {
        if (state)
            speex_echo_state_destroy(state);
    }
#else
    std::vector<float> weights, history;
    std::size_t position{0};
#endif
};
EchoCanceller::EchoCanceller() : impl_(std::make_unique<Impl>()) {}
EchoCanceller::~EchoCanceller() = default;
Status EchoCanceller::prepare(const EchoCancellerConfig &config) {
    if (config.sampleRate < 8000 || config.sampleRate > 48000 || config.frameSamples == 0 ||
        config.frameSamples > config.sampleRate / 10 || config.tailMs == 0 || config.tailMs > 500 ||
        config.referenceDelayMs > 1000)
        return RtcError::InvalidArgument;
    try {
        auto next = std::make_unique<Impl>();
        next->config = config;
        next->delay.resize(static_cast<std::size_t>(config.sampleRate) * config.referenceDelayMs / 1000);
        const auto taps = static_cast<std::size_t>(config.sampleRate) * config.tailMs / 1000;
#if CYRTC_HAVE_SPEEXDSP
        next->state = speex_echo_state_init(static_cast<int>(config.frameSamples), static_cast<int>(taps));
        if (!next->state)
            return RtcError::OutOfMemory;
        int rate = static_cast<int>(config.sampleRate);
        if (speex_echo_ctl(next->state, SPEEX_ECHO_SET_SAMPLING_RATE, &rate) != 0)
            return RtcError::CodecFailure;
        next->render.resize(config.frameSamples);
        next->capture.resize(config.frameSamples);
        next->output.resize(config.frameSamples);
#else
        next->weights.resize(taps);
        next->history.resize(taps);
#endif
        next->prepared = true;
        impl_.swap(next);
        return {};
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    }
}
void EchoCanceller::process(std::span<const float> render, std::span<const float> capture,
                            std::span<float> output) noexcept {
    auto &s = *impl_;
    if (!s.prepared || render.size() != s.config.frameSamples || capture.size() != render.size() ||
        output.size() < capture.size()) {
        std::copy_n(capture.begin(), std::min(capture.size(), output.size()), output.begin());
        return;
    }
    double inputEnergy = 1e-12, outputEnergy = 1e-12;
    for (std::size_t i = 0; i < capture.size(); ++i) {
        float reference = std::isfinite(render[i]) ? render[i] : 0.0F;
        if (!s.delay.empty()) {
            const float delayed = s.delay[s.delayPosition];
            s.delay[s.delayPosition] = reference;
            s.delayPosition = (s.delayPosition + 1) % s.delay.size();
            reference = delayed;
        }
        const float microphone = std::isfinite(capture[i]) ? capture[i] : 0.0F;
#if CYRTC_HAVE_SPEEXDSP
        s.render[i] = static_cast<spx_int16_t>(std::clamp(reference, -1.0F, 1.0F) * 32767.0F);
        s.capture[i] = static_cast<spx_int16_t>(std::clamp(microphone, -1.0F, 1.0F) * 32767.0F);
#else
        s.history[s.position] = reference;
        float estimate = 0.0F, energy = 1e-5F;
        std::size_t index = s.position;
        for (std::size_t tap = 0; tap < s.weights.size(); ++tap) {
            estimate += s.weights[tap] * s.history[index];
            energy += s.history[index] * s.history[index];
            index = index == 0 ? s.history.size() - 1 : index - 1;
        }
        const float error = microphone - estimate;
        // A conservative double-talk gate protects an already learned echo path.
        const bool doubleTalk = std::abs(microphone) > 4.0F * (std::abs(estimate) + 0.02F);
        const bool adapt = energy > 0.001F && !doubleTalk;
        if (adapt) {
            const float step = 0.35F * error / energy;
            index = s.position;
            for (std::size_t tap = 0; tap < s.weights.size(); ++tap) {
                s.weights[tap] += step * s.history[index];
                index = index == 0 ? s.history.size() - 1 : index - 1;
            }
        }
        s.stats.doubleTalk = doubleTalk;
        s.stats.adapting = adapt;
        s.position = (s.position + 1) % s.history.size();
        output[i] = std::clamp(error, -1.0F, 1.0F);
#endif
        inputEnergy += static_cast<double>(microphone) * microphone;
    }
#if CYRTC_HAVE_SPEEXDSP
    speex_echo_cancellation(s.state, s.capture.data(), s.render.data(), s.output.data());
    for (std::size_t i = 0; i < capture.size(); ++i)
        output[i] = static_cast<float>(s.output[i]) / 32768.0F;
#endif
    for (std::size_t i = 0; i < capture.size(); ++i)
        outputEnergy += static_cast<double>(output[i]) * output[i];
    s.stats.erleDb = 0.9 * s.stats.erleDb + 0.1 * 10.0 * std::log10(inputEnergy / outputEnergy);
}
void EchoCanceller::reset() noexcept {
    auto &s = *impl_;
    std::fill(s.delay.begin(), s.delay.end(), 0.0F);
    s.delayPosition = 0;
    s.stats = {};
#if CYRTC_HAVE_SPEEXDSP
    if (s.state)
        speex_echo_state_reset(s.state);
#else
    std::fill(s.weights.begin(), s.weights.end(), 0.0F);
    std::fill(s.history.begin(), s.history.end(), 0.0F);
    s.position = 0;
#endif
}
EchoCancellerStats EchoCanceller::stats() const noexcept {
    return impl_->stats;
}
std::string_view EchoCanceller::backend() const noexcept {
    return CYRTC_HAVE_SPEEXDSP ? "SpeexDSP" : "NLMS";
}
} // namespace cyrtc
