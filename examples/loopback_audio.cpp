// Headless, synthetic audio call. No microphone access or application UI is needed.
#include <CyRTC/Audio/AudioPipeline.hpp>
#include <CyTransport/Loopback/LoopbackBackend.hpp>
#include <array>
#include <cmath>
#include <cstdio>
#include <future>
#include <thread>

int main() {
    using namespace cyrtc;
    using namespace cytransport::loopback;
    auto hub = createLoopbackHub();
    auto alice = createLoopbackBackend(hub, makeLoopbackPeerId("alice"));
    auto bob = createLoopbackBackend(hub, makeLoopbackPeerId("bob"));
    AudioPipelineConfig config;
    config.useDevices = false;
    config.echoCancellation = false;
    auto a = AudioPipeline::create(config), b = AudioPipeline::create(config);
    if (!a || !b)
        return 1;
    auto accepted = std::make_shared<std::promise<std::shared_ptr<RtcSession>>>();
    auto answerFuture = accepted->get_future();
    if (!bob->registerProtocolHandler(std::string(kProtocolId),
                                      [audio = *b, accepted](const auto &peer, const auto &stream) {
                                          auto answer = RtcSession::answer(peer, stream);
                                          if (!answer || !audio->attach(*answer) || !(*answer)->start()) {
                                              accepted->set_value({});
                                              return;
                                          }
                                          accepted->set_value(*answer);
                                      }) ||
        !bob->listen())
        return 1;
    auto connected =
        std::make_shared<std::promise<cytransport::Result<std::shared_ptr<cytransport::IPeerSession>>>>();
    auto peerFuture = connected->get_future();
    cytransport::ConnectOptions options;
    options.peer = bob->localPeerId();
    if (!alice->connect(options, [connected](auto peer) { connected->set_value(std::move(peer)); }))
        return 1;
    if (peerFuture.wait_for(std::chrono::seconds{5}) != std::future_status::ready)
        return 1;
    auto peer = peerFuture.get();
    if (!peer)
        return 1;
    auto call = RtcSession::offer(*peer);
    if (!call || !(*a)->attach(*call) || !(*a)->start() || !(*b)->start() || !(*call)->start())
        return 1;
    if (answerFuture.wait_for(std::chrono::seconds{5}) != std::future_status::ready)
        return 1;
    auto answer = answerFuture.get();
    if (!answer)
        return 1;
    std::array<float, 480> input{}, output{};
    const float *in[]{input.data()};
    float *out[]{output.data()};
    const auto start = Clock::now();
    double energy = 0;
    for (int block = 0; block < 200; ++block) {
        for (std::size_t i = 0; i < input.size(); ++i)
            input[i] = 0.1F * std::sin(static_cast<float>(block * 480 + static_cast<int>(i)) * 0.0576F);
        output.fill(0);
        (*a)->processAudio({in, 1, 480}, {out, 1, 480});
        output.fill(0);
        (*b)->processAudio({in, 1, 480}, {out, 1, 480});
        for (float sample : output)
            energy += static_cast<double>(sample) * sample;
        std::this_thread::sleep_until(start + std::chrono::milliseconds{10 * (block + 1)});
    }
    (*call)->close();
    (*a)->stop();
    (*b)->stop();
    alice->shutdown();
    bob->shutdown();
    std::printf("Decoded %llu audio frames, output energy %.3f\n",
                static_cast<unsigned long long>((*b)->stats().framesDecoded), energy);
    return energy > 0 ? 0 : 1;
}
