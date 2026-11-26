#include "TestSupport.hpp"
#include <CyRTC/Audio/AudioPipeline.hpp>
#include <CyRTC/Audio/EchoCanceller.hpp>
#include <CyRTC/Audio/OpusCodec.hpp>
#include <array>
#include <cmath>

using namespace cyrtc;
CYRTC_TEST(aec_learns_a_delayed_echo) {
    EchoCanceller aec;
    EchoCancellerConfig config;
    config.tailMs = 8;
    CYRTC_REQUIRE(aec.prepare(config));
    std::array<float, 480> render{}, capture{}, out{};
    std::array<float, 17> history{};
    std::size_t position = 0;
    std::uint32_t random = 1;
    double before = 0, after = 0;
    for (int frame = 0; frame < 200; ++frame) {
        for (std::size_t i = 0; i < render.size(); ++i) {
            random = random * 1664525U + 1013904223U;
            render[i] = (static_cast<float>(random >> 16) / 32768.0F - 1.0F) * 0.04F;
            capture[i] = history[position] * 0.6F;
            history[position] = render[i];
            position = (position + 1) % history.size();
        }
        aec.process(render, capture, out);
        if (frame > 150)
            for (std::size_t i = 0; i < out.size(); ++i) {
                before += static_cast<double>(capture[i]) * capture[i];
                after += static_cast<double>(out[i]) * out[i];
            }
    }
    CYRTC_CHECK(after < before * 0.15);
    aec.reset();
    CYRTC_CHECK(aec.stats().erleDb == 0);
}
CYRTC_TEST(opus_encodes_decodes_and_conceals_when_available) {
    auto codec = createOpusCodec();
    CYRTC_CHECK(static_cast<bool>(codec) == isOpusAvailable());
    if (!codec)
        return;
    auto encoder = codec->createEncoder({});
    auto decoder = codec->createDecoder({});
    CYRTC_REQUIRE(encoder && decoder);
    std::array<float, 960> pcm{}, decoded{};
    for (std::size_t i = 0; i < pcm.size(); ++i)
        pcm[i] = 0.1F * std::sin(static_cast<float>(i) * 0.05F);
    std::vector<std::uint8_t> payload((*encoder)->maxPayloadSize());
    const auto size = (*encoder)->encode(pcm, payload);
    CYRTC_REQUIRE(size && *size > 0);
    payload.resize(*size);
    CYRTC_CHECK((*decoder)->decode(payload, decoded));
    CYRTC_CHECK((*decoder)->conceal(decoded));
    CYRTC_CHECK((*decoder)->recover(payload, decoded));
    CYRTC_CHECK(!(*encoder)->setExpectedPacketLoss(2));
}
