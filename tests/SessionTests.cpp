#include "TestTransport.hpp"
#include <CyRTC/CyRTC.hpp>
#include <atomic>

using namespace cyrtc;
using namespace cyrtctest;
namespace {
class MediaHandler final : public IAudioSessionHandler, public IVideoSessionHandler {
public:
    Monitor monitor;
    int audio{0}, video{0}, closed{0}, requests{0};
    std::vector<std::uint8_t> picture;
    std::vector<AudioCapability> audioCapabilities() override { return {{"pcmu", 48000, 1, 20, 384000}}; }
    std::vector<VideoCapability> videoCapabilities() override { return {{"test", 1280, 720, 30, 2000000}}; }
    void onAudioNegotiated(const std::shared_ptr<RtcSession> &, const AudioStreamParameters &) override {}
    void onVideoNegotiated(const std::shared_ptr<RtcSession> &, const VideoStreamParameters &) override {}
    void onAudioFrame(const std::shared_ptr<RtcSession> &, const ReceivedAudioFrame &) override {
        monitor.update([&] { ++audio; });
    }
    void onVideoFrame(const std::shared_ptr<RtcSession> &, const ReceivedVideoFrame &frame) override {
        monitor.update([&] {
            ++video;
            picture.assign(frame.payload.begin(), frame.payload.end());
        });
    }
    void onSessionClosed(const std::shared_ptr<RtcSession> &) override {
        monitor.update([&] { ++closed; });
    }
    void onKeyFrameRequested(const std::shared_ptr<RtcSession> &) override {
        monitor.update([&] { ++requests; });
    }
    void onTargetBitrateChanged(const std::shared_ptr<RtcSession> &, std::uint32_t) override {}
};
} // namespace
CYRTC_TEST(session_negotiates_fragments_and_closes_without_closing_transport) {
    Monitor monitor;
    std::shared_ptr<RtcSession> answering;
    auto a = std::make_shared<MediaHandler>(), b = std::make_shared<MediaHandler>();
    LoopbackLink link;
    CYRTC_REQUIRE(link.bob->registerProtocolHandler(std::string(kProtocolId),
                                                    [&](const auto &peer, const auto &stream) {
                                                        auto result = RtcSession::answer(peer, stream);
                                                        CYRTC_CHECK(result);
                                                        if (!result)
                                                            return;
                                                        auto session = *result;
                                                        session->setAudioHandler(b);
                                                        session->setVideoHandler(b);
                                                        monitor.update([&] { answering = session; });
                                                        CYRTC_CHECK(session->start());
                                                    }));
    CYRTC_REQUIRE(link.connect());
    auto filtered = std::make_shared<FilteredPeerSession>(link.aliceSession);
    filtered->setMaxDatagramSize(240);
    auto offer = RtcSession::offer(filtered);
    CYRTC_REQUIRE(offer);
    auto calling = *offer;
    calling->setAudioHandler(a);
    calling->setVideoHandler(a);
    calling->setCallbacks({[&](SessionState, RtcError) { monitor.update([] {}); }, {}, {}});
    CYRTC_REQUIRE(calling->start());
    CYRTC_REQUIRE(monitor.waitFor([&] { return answering && calling->state() == SessionState::Connected; }));
    const auto media = calling->negotiated();
    CYRTC_CHECK(media.audio && media.video);
    std::vector<std::uint8_t> payload(32768);
    for (std::size_t i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<std::uint8_t>(i);
    CYRTC_REQUIRE(calling->sendVideoFrame(48000, true, payload));
    CYRTC_REQUIRE(calling->sendAudioFrame(48000, {payload.data(), 960}));
    CYRTC_REQUIRE(b->monitor.waitFor([&] { return b->video == 1 && b->audio == 1; }));
    CYRTC_CHECK(b->monitor.read([&] { return b->picture == payload; }));
    CYRTC_CHECK(filtered->largestDatagram() <= 240);
    CYRTC_CHECK(calling->stats().video.packetsSent > 100);
    CYRTC_REQUIRE(answering->requestKeyFrame());
    CYRTC_REQUIRE(a->monitor.waitFor([&] { return a->requests == 1; }));
    filtered->setMetricsFilter([](LinkMetrics &metrics) { metrics.mode = ConnectionMode::Relayed; });
    std::this_thread::sleep_for(std::chrono::milliseconds{510});
    CYRTC_REQUIRE(calling->sendVideoFrame(49600, false, payload));
    CYRTC_CHECK(calling->targetVideoBitrate() <= 600000);
    calling->close();
    CYRTC_REQUIRE(b->monitor.waitFor([&] { return b->closed > 0; }));
    CYRTC_CHECK(link.aliceSession->isConnected());
    CYRTC_CHECK(link.bobSession->isConnected());
}

CYRTC_TEST(session_rejects_no_media_and_invalid_transport) {
    CYRTC_CHECK(!RtcSession::offer({}));
    LoopbackLink link;
    CYRTC_REQUIRE(link.connect());
    auto offer = RtcSession::offer(link.aliceSession);
    CYRTC_REQUIRE(offer);
    CYRTC_CHECK(offer->get()->start().error() == RtcError::NoCommonCodec);
}
