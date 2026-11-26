#include "TestTransport.hpp"
#include "TestCodecs.hpp"
#include <CyRTC/Audio/AudioPipeline.hpp>
#include <CyRTC/Audio/OpusCodec.hpp>
#include <CyRTC/Video/VideoPipeline.hpp>
#include <CyRTC/Video/OpenH264Codec.hpp>
#include <array>
#include <atomic>
#include <cmath>

using namespace cyrtc;
using namespace cyrtctest;
namespace {
void runCall(bool productionCodecs) {
    Monitor monitor;
    std::shared_ptr<RtcSession> answer;
    std::array<std::shared_ptr<AudioPipeline>, 2> audio;
    std::array<std::shared_ptr<VideoPipeline>, 2> video;
    std::array<std::atomic<int>, 2> pictures{};
    LoopbackLink link;
    for (std::size_t side = 0; side < 2; ++side) {
        AudioPipelineConfig ac;
        ac.useDevices = false;
        ac.echoCancellation = false;
        ac.clock = std::make_shared<MediaClock>();
        ac.codecs = {productionCodecs ? createOpusCodec() : createPcmuCodec()};
        auto a = AudioPipeline::create(ac);
        CYRTC_REQUIRE(a);
        audio[side] = *a;
        VideoPipelineConfig vc;
        vc.encoder.width = 64;
        vc.encoder.height = 48;
        vc.encoder.framesPerSecond = 25;
        vc.encoder.bitrateBps = 250000;
        vc.clock = ac.clock;
        vc.codecs = {productionCodecs ? createOpenH264Codec() : std::make_shared<RawVideoCodec>()};
        vc.outputFormat = PixelFormat::RGBA;
        auto v = VideoPipeline::create(vc);
        CYRTC_REQUIRE(v);
        video[side] = *v;
        video[side]->setCallbacks({[&, side](PeerId peer, VideoFrameView frame) {
                                       CYRTC_CHECK(!peer.isNull());
                                       CYRTC_CHECK(frame.isValid() && frame.format == PixelFormat::RGBA &&
                                                   frame.width == 64 && frame.height == 48);
                                       ++pictures[side];
                                   },
                                   [](RtcError) { CYRTC_CHECK(false); }});
        CYRTC_REQUIRE(audio[side]->start());
        CYRTC_REQUIRE(video[side]->start());
    }
    CYRTC_REQUIRE(link.bob->registerProtocolHandler(std::string(kProtocolId),
                                                    [&](const auto &peer, const auto &stream) {
                                                        auto result = RtcSession::answer(peer, stream);
                                                        CYRTC_CHECK(result);
                                                        if (!result)
                                                            return;
                                                        auto session = *result;
                                                        CYRTC_CHECK(audio[1]->attach(session));
                                                        CYRTC_CHECK(video[1]->attach(session));
                                                        monitor.update([&] { answer = session; });
                                                        CYRTC_CHECK(session->start());
                                                    }));
    CYRTC_REQUIRE(link.connect());
    auto filtered = std::make_shared<FilteredPeerSession>(link.aliceSession);
    filtered->setMaxDatagramSize(240);
    filtered->setDropFilter([count = 0](std::uint8_t, std::span<const std::uint8_t> bytes) mutable {
        const auto packet = parsePacket(bytes);
        if (!packet)
            return false;
        if (packet->header.kind == PacketKind::Audio && packet->header.fragmentIndex == 0)
            return ++count % 9 == 0;
        return packet->header.kind == PacketKind::Video && packet->header.frameNumber == 8 &&
               packet->header.fragmentIndex == 0;
    });
    auto offer = RtcSession::offer(filtered);
    CYRTC_REQUIRE(offer);
    auto call = *offer;
    CYRTC_REQUIRE(audio[0]->attach(call));
    CYRTC_REQUIRE(video[0]->attach(call));
    call->setCallbacks({[&](SessionState, RtcError) { monitor.update([] {}); }, {}, {}});
    CYRTC_REQUIRE(call->start());
    CYRTC_REQUIRE(monitor.waitFor([&] { return answer && call->state() == SessionState::Connected; }));
    VideoFrameBuffer image;
    CYRTC_REQUIRE(image.allocate(PixelFormat::I420, 64, 48));
    image.fillBlack();
    std::fill_n(image.data(0), 64 * 48, std::uint8_t{100});
    std::array<float, 480> microphone{}, output{};
    const float *inputs[]{microphone.data()};
    float *outputs[]{output.data()};
    double energy = 0;
    const auto begin = Clock::now();
    for (int block = 0; block < 220; ++block) {
        for (std::size_t i = 0; i < microphone.size(); ++i)
            microphone[i] = 0.12F * std::sin(static_cast<float>(block * 480 + static_cast<int>(i)) * 0.0576F);
        for (std::size_t side = 0; side < 2; ++side) {
            output.fill(0);
            // Split some callbacks into non-10ms parts: validates queue chunk accumulation.
            const cydsp::AudioBlock<const float> in{inputs, 1, 480};
            const cydsp::AudioBlock<float> out{outputs, 1, 480};
            audio[side]->processAudio(in.subBlock(0, 137), out.subBlock(0, 137));
            audio[side]->processAudio(in.subBlock(137, 343), out.subBlock(137, 343));
            for (float value : output)
                energy += static_cast<double>(value) * value;
            if (block % 4 == 0)
                CYRTC_REQUIRE(video[side]->submitFrame(image.view()));
        }
        std::this_thread::sleep_until(begin + std::chrono::milliseconds{10 * (block + 1)});
    }
    CYRTC_CHECK(energy > 1.0);
    CYRTC_CHECK(pictures[0].load() > 10 && pictures[1].load() > 10);
    CYRTC_CHECK(audio[1]->stats().framesConcealed > 0);
    CYRTC_CHECK(audio[0]->stats().framesDecoded > 20 && audio[1]->stats().framesDecoded > 20);
    CYRTC_CHECK(audio[0]->stats().codecErrors == 0 && audio[1]->stats().codecErrors == 0);
    CYRTC_CHECK(filtered->largestDatagram() <= 240);
    CYRTC_CHECK(filtered->datagramsDropped() > 0);
    CYRTC_CHECK(call->stats().keyFrameRequestsReceived > 0);
    CYRTC_CHECK(answer->playoutClock()->isAnchored());
    call->close();
    for (std::size_t side = 0; side < 2; ++side) {
        audio[side]->stop();
        video[side]->stop();
    }
}
} // namespace
CYRTC_TEST(call_bidirectional_audio_video_recovers_packet_loss) {
    runCall(false);
}
CYRTC_TEST(call_with_opus_and_openh264_when_linked) {
    if (!isOpusAvailable() || !isOpenH264Available()) {
        std::printf("  optional Opus/OpenH264 not linked; portable call tested separately\n");
        return;
    }
    runCall(true);
}

CYRTC_TEST(audio_mixes_two_remote_participants) {
    Monitor monitor;
    std::vector<std::shared_ptr<RtcSession>> answers;
    AudioPipelineConfig config;
    config.useDevices = false;
    config.echoCancellation = false;
    config.codecs = {createPcmuCodec()};
    auto mixer = AudioPipeline::create(config);
    auto first = AudioPipeline::create(config), second = AudioPipeline::create(config);
    CYRTC_REQUIRE(mixer && first && second);
    LoopbackLink firstLink, secondLink;
    auto accept = [&](const auto &peer, const auto &stream) {
        auto session = RtcSession::answer(peer, stream);
        CYRTC_CHECK(session);
        if (!session)
            return;
        CYRTC_CHECK((*mixer)->attach(*session));
        monitor.update([&] { answers.push_back(*session); });
        CYRTC_CHECK((*session)->start());
    };
    CYRTC_REQUIRE(firstLink.bob->registerProtocolHandler(std::string(kProtocolId), accept));
    CYRTC_REQUIRE(secondLink.bob->registerProtocolHandler(std::string(kProtocolId), accept));
    CYRTC_REQUIRE(firstLink.connect() && secondLink.connect());
    auto a = RtcSession::offer(firstLink.aliceSession), b = RtcSession::offer(secondLink.aliceSession);
    CYRTC_REQUIRE(a && b);
    CYRTC_REQUIRE((*first)->attach(*a) && (*second)->attach(*b));
    CYRTC_REQUIRE((*mixer)->start() && (*first)->start() && (*second)->start());
    CYRTC_REQUIRE((*a)->start() && (*b)->start());
    CYRTC_REQUIRE(monitor.waitFor([&] { return answers.size() == 2; }));
    std::array<float, 480> one{}, two{}, silence{}, output{};
    one.fill(0.1F);
    two.fill(0.2F);
    const float *p1[]{one.data()}, *p2[]{two.data()}, *zero[]{silence.data()};
    float *out[]{output.data()};
    const auto start = Clock::now();
    std::size_t mixedSamples = 0, invalidSamples = 0;
    for (int block = 0; block < 90; ++block) {
        output.fill(0);
        (*first)->processAudio({p1, 1, 480}, {out, 1, 480});
        output.fill(0);
        (*second)->processAudio({p2, 1, 480}, {out, 1, 480});
        output.fill(0);
        (*mixer)->processAudio({zero, 1, 480}, {out, 1, 480});
        if (block >= 60)
            for (float sample : output) {
                // VM scheduling can legitimately insert underrun silence or PLC. Verify the
                // actual sum while both streams are available, independently of those deadlines.
                if (sample > 0.27F && sample < 0.33F)
                    ++mixedSamples;
                if (!std::isfinite(sample) || sample < -0.01F || sample > 0.33F)
                    ++invalidSamples;
            }
        std::this_thread::sleep_until(start + std::chrono::milliseconds{10 * (block + 1)});
    }
    const auto stats = (*mixer)->stats();
    std::printf("  mixed samples=%zu invalid=%zu decoded=%llu underruns=%llu\n", mixedSamples,
                invalidSamples, static_cast<unsigned long long>(stats.framesDecoded),
                static_cast<unsigned long long>(stats.renderUnderruns));
    CYRTC_CHECK(mixedSamples >= 4800); // At least 100 ms of the expected 0.1 + 0.2 sum.
    CYRTC_CHECK(invalidSamples == 0 && stats.codecErrors == 0 && stats.framesDecoded > 40);
    (*a)->close();
    (*b)->close();
    (*mixer)->stop();
    (*first)->stop();
    (*second)->stop();
}
