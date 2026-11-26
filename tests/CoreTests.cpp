// Unit tests of CyRTC::Core that need no transport: wire format, fragmentation, jitter buffers,
// clock, negotiation, bitrate control and the built-in fallback codec. Every test is deterministic:
// time is passed in, never read.

#include "TestSupport.hpp"

#include <CyRTC/CyRTC.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

using namespace cyrtc;
using namespace std::chrono_literals;

CYRTC_TEST(AssemblerRejectsInvalidViewsAndInconsistentFragments) {
    FrameAssembler assembler;
    const std::array<std::uint8_t, 2> bytes{1, 2};
    PacketView packet;
    packet.header.fragmented = true;
    packet.header.fragmentCount = 2;
    packet.header.fragmentIndex = 2;
    packet.payload = bytes;
    CYRTC_CHECK(assembler.push(packet, Clock::now()) == nullptr);
    packet.header.fragmentIndex = 0;
    CYRTC_CHECK(assembler.push(packet, Clock::now()) == nullptr);
    packet.header.fragmentIndex = 1;
    packet.header.timestamp = 123; // A different frame cannot fill this one's last fragment.
    CYRTC_CHECK(assembler.push(packet, Clock::now()) == nullptr);
    CYRTC_CHECK(assembler.stats().malformedPackets == 2);
    packet.header.timestamp = 0;
    CYRTC_CHECK(assembler.push(packet, Clock::now()) != nullptr);
}

namespace {

std::vector<std::uint8_t> pattern(std::size_t size, std::uint8_t seed) {
    std::vector<std::uint8_t> bytes(size);
    for (std::size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<std::uint8_t>(seed + i * 7);
    }
    return bytes;
}

/// Packetizes one frame and returns its datagrams.
std::vector<std::vector<std::uint8_t>> packetizeFrame(FramePacketizer &packetizer,
                                                      const FrameDescriptor &frame,
                                                      const std::vector<std::uint8_t> &payload,
                                                      std::size_t maxDatagramSize) {
    std::vector<std::vector<std::uint8_t>> datagrams;
    const Result<std::size_t> count =
        packetizer.packetize(frame, payload, maxDatagramSize, [&](std::span<const std::uint8_t> packet) {
            datagrams.emplace_back(packet.begin(), packet.end());
            return true;
        });
    CYRTC_CHECK(count.hasValue());
    CYRTC_CHECK(!count || *count == datagrams.size());
    return datagrams;
}

} // namespace

// --- Types and clock -------------------------------------------------------------------------------

CYRTC_TEST(MediaTimebaseConversionsAreExact) {
    CYRTC_CHECK(millisToTicks(20) == 960);
    CYRTC_CHECK(microsToTicks(20'000) == 960);
    CYRTC_CHECK(ticksToMicros(960) == 20'000);
    CYRTC_CHECK(ticksToMicros(48'000) == 1'000'000);
}

CYRTC_TEST(MediaClockRunsFreelyThenFollowsItsAnchor) {
    MediaClock clock;
    const TimePoint start = Clock::now();
    CYRTC_CHECK(!clock.isAnchored());
    // Free-running: one second of local time is one second of media time.
    CYRTC_CHECK(clock.at(start + 1s) - clock.at(start) == 48'000);

    clock.anchor(1'000'000, start);
    CYRTC_CHECK(clock.isAnchored());
    CYRTC_CHECK(clock.at(start) == 1'000'000);
    CYRTC_CHECK(clock.at(start + 500ms) == 1'000'000 + 24'000);
    CYRTC_CHECK(clock.timeOf(1'000'000 + 48'000) == start + 1s);
    CYRTC_CHECK(clock.anchorAge(start + 250ms) == 250ms);

    // A smoothed anchor moves only part of the way towards the new mapping.
    clock.anchor(1'000'000 + 4'800, start, 0.9); // 100 ms ahead
    const MediaTicks moved = clock.at(start) - 1'000'000;
    CYRTC_CHECK(moved > 400 && moved < 560); // about 10 ms

    clock.reset();
    CYRTC_CHECK(!clock.isAnchored());
}

CYRTC_TEST(UnwrapperExtendsCountersAcrossWrapAround) {
    Unwrapper<std::uint16_t> unwrapper;
    CYRTC_CHECK(unwrapper.unwrap(65534) == 65534);
    CYRTC_CHECK(unwrapper.unwrap(65535) == 65535);
    CYRTC_CHECK(unwrapper.unwrap(0) == 65536);
    CYRTC_CHECK(unwrapper.unwrap(2) == 65538);
    CYRTC_CHECK(unwrapper.unwrap(65535) == 65535); // Reordered across the wrap.
    CYRTC_CHECK(unwrapper.unwrap(3) == 65539);

    Unwrapper<std::uint32_t> wide;
    CYRTC_CHECK(wide.unwrap(0xFFFFFF00U) == 0xFFFFFF00LL);
    CYRTC_CHECK(wide.unwrap(0x00000100U) == 0x100000100LL);
}

// --- Wire format -----------------------------------------------------------------------------------

CYRTC_TEST(PacketHeaderRoundTrips) {
    PacketHeader header;
    header.kind = PacketKind::Video;
    header.keyFrame = true;
    header.fragmented = true;
    header.payloadType = 3;
    header.sequence = 0xBEEF;
    header.timestamp = 0xDEADBEEF;
    header.frameNumber = 0x1234;
    header.fragmentIndex = 7;
    header.fragmentCount = 9;

    std::vector<std::uint8_t> datagram(kMaxPacketHeaderSize + 5, 0xAA);
    CYRTC_REQUIRE(writePacketHeader(header, datagram) == kMaxPacketHeaderSize);

    const Result<PacketView> parsed = parsePacket(datagram);
    CYRTC_REQUIRE(parsed.hasValue());
    CYRTC_CHECK(parsed->header.kind == PacketKind::Video);
    CYRTC_CHECK(parsed->header.keyFrame);
    CYRTC_CHECK(parsed->header.fragmented);
    CYRTC_CHECK(parsed->header.payloadType == 3);
    CYRTC_CHECK(parsed->header.sequence == 0xBEEF);
    CYRTC_CHECK(parsed->header.timestamp == 0xDEADBEEF);
    CYRTC_CHECK(parsed->header.frameNumber == 0x1234);
    CYRTC_CHECK(parsed->header.fragmentIndex == 7);
    CYRTC_CHECK(parsed->header.fragmentCount == 9);
    CYRTC_CHECK(parsed->payload.size() == 5);

    // An unfragmented packet uses the short header.
    header.fragmented = false;
    CYRTC_CHECK(writePacketHeader(header, datagram) == kPacketHeaderSize);
}

CYRTC_TEST(MalformedPacketsAreRejected) {
    std::vector<std::uint8_t> datagram(kMaxPacketHeaderSize, 0);
    PacketHeader header;
    header.fragmented = true;
    header.fragmentIndex = 0;
    header.fragmentCount = 2;
    CYRTC_REQUIRE(writePacketHeader(header, datagram) != 0);

    CYRTC_CHECK(!parsePacket(std::span(datagram).first(kPacketHeaderSize - 1))); // Truncated.
    CYRTC_CHECK(!parsePacket(std::span(datagram).first(kPacketHeaderSize + 1))); // Fragment fields cut.

    std::vector<std::uint8_t> wrongVersion = datagram;
    wrongVersion[0] = static_cast<std::uint8_t>(wrongVersion[0] ^ 0xC0);
    CYRTC_CHECK(!parsePacket(wrongVersion));

    std::vector<std::uint8_t> badIndex = datagram;
    badIndex[11] = 5; // Index 5 of 2.
    CYRTC_CHECK(!parsePacket(badIndex));

    std::vector<std::uint8_t> unknownKind = datagram;
    unknownKind[0] = static_cast<std::uint8_t>(unknownKind[0] | 0x30);
    CYRTC_CHECK(!parsePacket(unknownKind));
}

CYRTC_TEST(ReceiverReportRoundTrips) {
    ReceiverReport report;
    report.audioLossRatio = 0.25F;
    report.videoLossRatio = 0.5F;
    report.audioJitterMs = 37;
    report.videoFramesDropped = 4;

    std::vector<std::uint8_t> datagram(64);
    const std::size_t size = writeReceiverReport(report, 12, datagram);
    CYRTC_REQUIRE(size == kPacketHeaderSize + kReceiverReportSize);

    const Result<PacketView> packet = parsePacket(std::span(datagram).first(size));
    CYRTC_REQUIRE(packet.hasValue());
    CYRTC_CHECK(packet->header.kind == PacketKind::Feedback);
    CYRTC_CHECK(packet->header.payloadType == kFeedbackReceiverReport);

    const Result<ReceiverReport> parsed = parseReceiverReport(packet->payload);
    CYRTC_REQUIRE(parsed.hasValue());
    CYRTC_CHECK(std::abs(parsed->audioLossRatio - 0.25F) < 0.001F);
    CYRTC_CHECK(std::abs(parsed->videoLossRatio - 0.5F) < 0.001F);
    CYRTC_CHECK(parsed->audioJitterMs == 37);
    CYRTC_CHECK(parsed->videoFramesDropped == 4);
}

// --- Fragmentation and reassembly ------------------------------------------------------------------

CYRTC_TEST(SmallFrameTravelsInOnePacket) {
    FramePacketizer packetizer;
    FrameDescriptor frame;
    frame.kind = PacketKind::Audio;
    frame.frameNumber = 1;
    const std::vector<std::uint8_t> payload = pattern(120, 1);
    const auto datagrams = packetizeFrame(packetizer, frame, payload, 1200);
    CYRTC_REQUIRE(datagrams.size() == 1);
    CYRTC_CHECK(datagrams[0].size() == kPacketHeaderSize + payload.size());

    FrameAssembler assembler;
    const Result<PacketView> packet = parsePacket(datagrams[0]);
    CYRTC_REQUIRE(packet.hasValue());
    const AssembledFrame *assembled = assembler.push(*packet, Clock::now());
    CYRTC_REQUIRE(assembled != nullptr);
    CYRTC_CHECK(
        std::equal(payload.begin(), payload.end(), assembled->payload.begin(), assembled->payload.end()));
}

CYRTC_TEST(LargeFrameIsFragmentedWithinTheDatagramSize) {
    constexpr std::size_t kMaxDatagram = 500;
    FramePacketizer packetizer;
    FrameDescriptor frame;
    frame.kind = PacketKind::Video;
    frame.keyFrame = true;
    frame.timestamp = 4242;
    frame.frameNumber = 77;
    const std::vector<std::uint8_t> payload = pattern(10'000, 3);
    auto datagrams = packetizeFrame(packetizer, frame, payload, kMaxDatagram);
    CYRTC_REQUIRE(datagrams.size() == 21); // ceil(10000 / (500 - 14))
    for (const auto &datagram : datagrams) {
        CYRTC_CHECK(datagram.size() <= kMaxDatagram);
    }

    // Delivered backwards and with one duplicate: the frame still comes out once, intact.
    std::reverse(datagrams.begin(), datagrams.end());
    const auto duplicate = datagrams[1];
    datagrams.push_back(duplicate);
    std::rotate(datagrams.begin() + 3, datagrams.end() - 1, datagrams.end());
    FrameAssembler assembler;
    const TimePoint now = Clock::now();
    int completed = 0;
    for (const auto &datagram : datagrams) {
        const Result<PacketView> packet = parsePacket(datagram);
        CYRTC_REQUIRE(packet.hasValue());
        if (const AssembledFrame *assembled = assembler.push(*packet, now)) {
            ++completed;
            CYRTC_CHECK(assembled->keyFrame);
            CYRTC_CHECK(assembled->timestamp == 4242);
            CYRTC_CHECK(assembled->frameNumber == 77);
            CYRTC_CHECK(std::equal(payload.begin(), payload.end(), assembled->payload.begin(),
                                   assembled->payload.end()));
        }
    }
    CYRTC_CHECK(completed == 1);
    CYRTC_CHECK(assembler.stats().duplicatePackets == 1);

    // A late copy of a fragment of the delivered frame is recognised, not treated as a new frame.
    const Result<PacketView> late = parsePacket(datagrams[0]);
    CYRTC_REQUIRE(late.hasValue());
    CYRTC_CHECK(assembler.push(*late, now) == nullptr);
    CYRTC_CHECK(assembler.stats().framesDropped == 0);
}

CYRTC_TEST(FrameMissingAFragmentIsGivenUp) {
    FramePacketizer packetizer;
    FrameAssemblerConfig config;
    config.timeout = 100ms;
    FrameAssembler assembler(config);
    TimePoint now = Clock::now();

    FrameDescriptor frame;
    frame.kind = PacketKind::Video;
    frame.frameNumber = 0;
    auto first = packetizeFrame(packetizer, frame, pattern(3000, 1), 600);
    first.erase(first.begin() + 2); // Lost in transit.
    for (const auto &datagram : first) {
        CYRTC_CHECK(assembler.push(*parsePacket(datagram), now) == nullptr);
    }

    // The next frame completes; the broken one times out and is counted.
    now += 200ms;
    frame.frameNumber = 1;
    int completed = 0;
    for (const auto &datagram : packetizeFrame(packetizer, frame, pattern(3000, 2), 600)) {
        if (assembler.push(*parsePacket(datagram), now) != nullptr) {
            ++completed;
        }
    }
    CYRTC_CHECK(completed == 1);
    CYRTC_CHECK(assembler.stats().framesDropped == 1);
    CYRTC_CHECK(assembler.stats().framesCompleted == 1);
}

CYRTC_TEST(PacketizerRefusesADatagramSizeWithoutRoom) {
    FramePacketizer packetizer;
    const std::vector<std::uint8_t> payload = pattern(100, 0);
    const Result<std::size_t> result = packetizer.packetize(
        {}, payload, kMaxPacketHeaderSize, [](std::span<const std::uint8_t>) { return true; });
    CYRTC_CHECK(!result && result.error() == RtcError::MessageTooLarge);

    // A sink that refuses a datagram aborts the frame.
    const Result<std::size_t> refused =
        packetizer.packetize({}, payload, 1200, [](std::span<const std::uint8_t>) { return false; });
    CYRTC_CHECK(!refused && refused.error() == RtcError::TransportFailure);
}

// --- Audio jitter buffer ---------------------------------------------------------------------------

namespace {

/// Feeds frame `number` as if it arrived exactly on time, 20 ms after the previous one.
void pushOnTime(AudioJitterBuffer &buffer, std::int64_t number, TimePoint start) {
    const std::vector<std::uint8_t> payload{static_cast<std::uint8_t>(number)};
    buffer.push(number, number * 960, payload, start + number * 20ms);
}

} // namespace

CYRTC_TEST(AudioJitterBufferReordersAndPlaysInOrder) {
    AudioJitterConfig config;
    config.initialDelayMs = 40;
    AudioJitterBuffer buffer(config);
    const TimePoint start = Clock::now();

    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Buffering);
    pushOnTime(buffer, 0, start);
    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Buffering); // 20 ms buffered, 40 wanted.
    pushOnTime(buffer, 2, start);                                       // Arrives before frame 1.
    pushOnTime(buffer, 1, start);
    pushOnTime(buffer, 1, start); // Duplicate.

    for (std::int64_t expected = 0; expected < 3; ++expected) {
        const AudioPopResult result = buffer.pop(start);
        CYRTC_REQUIRE(result.status == AudioPopStatus::Frame);
        CYRTC_CHECK(result.frameNumber == expected);
        CYRTC_CHECK(result.timestamp == expected * 960);
        CYRTC_REQUIRE(result.payload.size() == 1);
        CYRTC_CHECK(result.payload[0] == expected);
    }
    CYRTC_CHECK(buffer.stats().framesDuplicate == 1);
    CYRTC_CHECK(buffer.stats().framesPlayed == 3);
}

CYRTC_TEST(AudioJitterBufferReportsLossWithTheFollowingFrame) {
    AudioJitterConfig config;
    config.initialDelayMs = 20;
    config.minDelayMs = 20;
    AudioJitterBuffer buffer(config);
    const TimePoint start = Clock::now();

    pushOnTime(buffer, 0, start);
    pushOnTime(buffer, 2, start); // Frame 1 never arrives.
    pushOnTime(buffer, 3, start);

    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Frame);
    const AudioPopResult lost = buffer.pop(start);
    CYRTC_REQUIRE(lost.status == AudioPopStatus::Lost);
    CYRTC_CHECK(lost.frameNumber == 1);
    CYRTC_CHECK(lost.timestamp == 960);
    // The frame after the hole is offered, for codecs that carry forward error correction.
    CYRTC_REQUIRE(lost.nextPayload.size() == 1);
    CYRTC_CHECK(lost.nextPayload[0] == 2);

    CYRTC_CHECK(buffer.pop(start).frameNumber == 2);
    CYRTC_CHECK(buffer.pop(start).frameNumber == 3);
    CYRTC_CHECK(buffer.stats().framesLost == 1);

    // Frame 1 finally shows up: too late.
    pushOnTime(buffer, 1, start);
    CYRTC_CHECK(buffer.stats().framesLate == 1);
}

CYRTC_TEST(AudioJitterBufferConcealsAnUnderrunThenRefills) {
    AudioJitterConfig config;
    config.initialDelayMs = 20;
    config.minDelayMs = 20;
    config.maxConcealmentMs = 60;
    AudioJitterBuffer buffer(config);
    const TimePoint start = Clock::now();

    pushOnTime(buffer, 0, start);
    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Frame);

    // The network stalls: conceal, without giving up on the frame.
    const AudioPopResult underrun = buffer.pop(start);
    CYRTC_CHECK(underrun.status == AudioPopStatus::Underrun);
    CYRTC_CHECK(underrun.frameNumber == 1);
    // An underrun means the delay was too short: the target grows.
    CYRTC_CHECK(buffer.stats().targetDelayMs > 20);

    // The frame arrives after all and is played: the delay grew instead of losing audio.
    pushOnTime(buffer, 1, start);
    const AudioPopResult recovered = buffer.pop(start);
    CYRTC_CHECK(recovered.status == AudioPopStatus::Frame && recovered.frameNumber == 1);

    // A long silence ends the concealment and the stream starts over when it comes back.
    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Underrun);
    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Underrun);
    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Underrun);
    CYRTC_CHECK(buffer.pop(start).status == AudioPopStatus::Buffering);
    for (std::int64_t number = 50; number < 60; ++number) {
        pushOnTime(buffer, number, start);
    }
    const AudioPopResult restarted = buffer.pop(start);
    CYRTC_CHECK(restarted.status == AudioPopStatus::Frame && restarted.frameNumber == 50);
}

CYRTC_TEST(AudioJitterBufferGrowsItsDelayWithJitterAndShrinksItsBacklog) {
    AudioJitterBuffer buffer;
    const TimePoint start = Clock::now();
    const std::vector<std::uint8_t> payload{0};

    // Steady arrivals: the target stays at the minimum.
    for (std::int64_t number = 0; number < 50; ++number) {
        buffer.push(number, number * 960, payload, start + number * 20ms);
    }
    CYRTC_CHECK(buffer.stats().targetDelayMs == buffer.config().minDelayMs);

    // Arrivals that alternate between early and 60 ms late: the target rises above the jitter.
    for (std::int64_t number = 50; number < 150; ++number) {
        const auto lateness = number % 2 == 0 ? 0ms : 60ms;
        buffer.push(number, number * 960, payload, start + number * 20ms + lateness);
    }
    CYRTC_CHECK(buffer.stats().jitterMs > 20.0);
    CYRTC_CHECK(buffer.stats().targetDelayMs >= 60);

    // Nobody pulled for 3 seconds: the buffer kept at most maxFrames and discarded the rest.
    CYRTC_CHECK(buffer.stats().framesDiscarded == 150 - buffer.config().maxFrames);

    // Pulling at the frame rate with a backlog far above the target drops frames now and then
    // until the delay is back near the target.
    const std::uint32_t before = buffer.stats().currentDelayMs;
    std::int64_t next = 150;
    for (int i = 0; i < 400; ++i) {
        buffer.push(next, next * 960, payload, start + next * 20ms);
        ++next;
        static_cast<void>(buffer.pop(start));
    }
    CYRTC_CHECK(buffer.stats().currentDelayMs < before);
    CYRTC_CHECK(buffer.stats().currentDelayMs <= buffer.stats().targetDelayMs + 3 * 20);
}

// --- Video jitter buffer ---------------------------------------------------------------------------

namespace {

EncodedVideoFrame videoFrame(std::int64_t number, bool keyFrame, TimePoint arrival) {
    EncodedVideoFrame frame;
    frame.frameNumber = number;
    frame.timestamp = number * 1600; // 30 frames per second.
    frame.keyFrame = keyFrame;
    frame.payload = {static_cast<std::uint8_t>(number)};
    frame.arrival = arrival;
    return frame;
}

} // namespace

CYRTC_TEST(VideoJitterBufferWaitsForAKeyFrameAndFollowsTheCadence) {
    VideoJitterConfig config;
    config.targetDelayMs = 50;
    VideoJitterBuffer buffer(config);
    const TimePoint start = Clock::now();

    CYRTC_CHECK(buffer.needsKeyFrame());
    buffer.push(videoFrame(5, false, start)); // Undecodable: the stream was joined mid-way.
    CYRTC_CHECK(!buffer.pop(start + 1s, nullptr));
    CYRTC_CHECK(buffer.needsKeyFrame());

    buffer.push(videoFrame(6, true, start));
    buffer.push(videoFrame(7, false, start + 33ms));
    CYRTC_CHECK(!buffer.needsKeyFrame());

    // Not before the playout delay has elapsed...
    CYRTC_CHECK(!buffer.pop(start + 20ms, nullptr));
    CYRTC_CHECK(buffer.nextDeadline(start + 20ms, nullptr) == start + 50ms);
    // ...then one frame per frame period.
    const auto key = buffer.pop(start + 50ms, nullptr);
    CYRTC_REQUIRE(key.has_value());
    CYRTC_CHECK(key->frameNumber == 6 && key->keyFrame);
    CYRTC_CHECK(!buffer.pop(start + 60ms, nullptr));
    const auto delta = buffer.pop(start + 84ms, nullptr);
    CYRTC_REQUIRE(delta.has_value());
    CYRTC_CHECK(delta->frameNumber == 7);
}

CYRTC_TEST(VideoJitterBufferAsksForAKeyFrameAfterALoss) {
    VideoJitterConfig config;
    config.targetDelayMs = 0;
    config.reorderWaitMs = 30;
    VideoJitterBuffer buffer(config);
    const TimePoint start = Clock::now();

    buffer.push(videoFrame(0, true, start));
    CYRTC_CHECK(buffer.pop(start, nullptr).has_value());

    // Frame 1 is lost. Frame 2 waits a moment in case 1 is only reordered...
    buffer.push(videoFrame(2, false, start + 66ms));
    CYRTC_CHECK(!buffer.pop(start + 70ms, nullptr));
    CYRTC_CHECK(!buffer.needsKeyFrame());
    // ...then the chain is declared broken and the undecodable frames are dropped.
    CYRTC_CHECK(!buffer.pop(start + 100ms, nullptr));
    CYRTC_CHECK(buffer.needsKeyFrame());
    buffer.push(videoFrame(3, false, start + 100ms));
    CYRTC_CHECK(!buffer.pop(start + 200ms, nullptr));
    CYRTC_CHECK(buffer.stats().chainBreaks == 1);

    // The key frame repairs the stream.
    buffer.push(videoFrame(4, true, start + 200ms));
    CYRTC_CHECK(!buffer.needsKeyFrame());
    const auto repaired = buffer.pop(start + 200ms, nullptr);
    CYRTC_REQUIRE(repaired.has_value());
    CYRTC_CHECK(repaired->frameNumber == 4);

    // A reordered frame that does arrive in time keeps the chain alive.
    buffer.push(videoFrame(6, false, start + 266ms));
    CYRTC_CHECK(!buffer.pop(start + 270ms, nullptr));
    buffer.push(videoFrame(5, false, start + 275ms));
    CYRTC_CHECK(buffer.pop(start + 275ms, nullptr)->frameNumber == 5);
    CYRTC_CHECK(buffer.pop(start + 275ms, nullptr)->frameNumber == 6);
    CYRTC_CHECK(!buffer.needsKeyFrame());
}

CYRTC_TEST(VideoJitterBufferFollowsTheAudioPlayoutClock) {
    VideoJitterBuffer buffer;
    const TimePoint start = Clock::now();

    // Audio is playing the media time 0 at `start + 200 ms`: the sound is 200 ms behind the network.
    MediaClock playout;
    playout.anchor(0, start + 200ms);

    buffer.push(videoFrame(0, true, start));
    buffer.push(videoFrame(1, false, start + 33ms));

    // Without the clock the frame would be due after the 60 ms default delay; with it, the picture
    // waits for its sound.
    CYRTC_CHECK(!buffer.pop(start + 100ms, &playout));
    CYRTC_CHECK(buffer.nextDeadline(start + 100ms, &playout) == start + 200ms);
    const auto first = buffer.pop(start + 200ms, &playout);
    CYRTC_REQUIRE(first.has_value());
    CYRTC_CHECK(buffer.stats().audioSynchronized);
    CYRTC_CHECK(!buffer.pop(start + 220ms, &playout));
    CYRTC_CHECK(buffer.pop(start + 234ms, &playout).has_value());

    // When audio stops anchoring the clock, video falls back to its own cadence.
    buffer.push(videoFrame(2, false, start + 2s));
    const auto late = buffer.pop(start + 2s + 60ms, &playout);
    CYRTC_REQUIRE(late.has_value());
    CYRTC_CHECK(!buffer.stats().audioSynchronized);
}

// --- Negotiation -----------------------------------------------------------------------------------

CYRTC_TEST(NegotiationPicksTheFirstCommonCodecAndTheTightestLimits) {
    MediaCapabilities offered;
    offered.audio = {{"opus", 48000, 1, 20, 64000}, {"pcmu", 48000, 1, 20, 384000}};
    offered.video = {{"av1", 1920, 1080, 60, 4'000'000}, {"h264", 1920, 1080, 30, 2'500'000}};

    MediaCapabilities local;
    local.audio = {{"pcmu", 48000, 1, 20, 384000}, {"opus", 48000, 1, 20, 32000}};
    local.video = {{"h264", 1280, 720, 60, 1'500'000}};

    const NegotiatedMedia media = negotiate(offered, local);
    CYRTC_REQUIRE(media.audio.has_value());
    CYRTC_CHECK(media.audio->codec == "opus"); // The offer's order decides.
    CYRTC_CHECK(media.audio->payloadType == 0);
    CYRTC_CHECK(media.audio->maxBitrateBps == 32000);

    CYRTC_REQUIRE(media.video.has_value());
    CYRTC_CHECK(media.video->codec == "h264");
    CYRTC_CHECK(media.video->payloadType == 1);
    CYRTC_CHECK(media.video->maxWidth == 1280 && media.video->maxHeight == 720);
    CYRTC_CHECK(media.video->maxFramesPerSecond == 30);
    CYRTC_CHECK(media.video->maxBitrateBps == 1'500'000);

    // No common video codec: the call is audio only. Nothing in common at all: empty.
    local.video = {{"vp9", 1280, 720, 30, 1'000'000}};
    CYRTC_CHECK(!negotiate(offered, local).video);
    local.audio.clear();
    CYRTC_CHECK(negotiate(offered, local).empty());
}

// --- Bitrate control -------------------------------------------------------------------------------

CYRTC_TEST(BitrateControllerCutsOnLossAndRecoversOnACleanLink) {
    BitrateControllerConfig config;
    config.startBitrateBps = 1'000'000;
    config.maxBitrateBps = 2'000'000;
    BitrateController controller(config);
    TimePoint now = Clock::now();

    LinkMetrics link;
    link.mode = ConnectionMode::DirectLAN;
    link.rttMs = 20;

    // 20 % loss: one cut of loss / 2, then a pause before the next one.
    link.packetLossRatio = 0.20;
    BitrateDecision decision = controller.update(link, 0.0, now);
    CYRTC_CHECK(decision.reason == BitrateReason::LossDecrease);
    CYRTC_CHECK(decision.bitrateBps == 900'000);
    now += 100ms;
    decision = controller.update(link, 0.0, now);
    CYRTC_CHECK(decision.reason == BitrateReason::Hold);
    CYRTC_CHECK(decision.bitrateBps == 900'000);

    // Moderate loss holds the rate.
    link.packetLossRatio = 0.05;
    now += 1s;
    CYRTC_CHECK(controller.update(link, 0.0, now).reason == BitrateReason::Hold);

    // The receiver's report counts as much as the transport's own figure.
    link.packetLossRatio = 0.0;
    now += 1s;
    decision = controller.update(link, 0.30, now);
    CYRTC_CHECK(decision.reason == BitrateReason::LossDecrease);
    CYRTC_CHECK(decision.bitrateBps == 765'000);

    // A clean link climbs back, up to the maximum.
    for (int i = 0; i < 40; ++i) {
        now += 1s;
        decision = controller.update(link, 0.0, now);
    }
    CYRTC_CHECK(decision.bitrateBps == 2'000'000);
    CYRTC_CHECK(decision.reason == BitrateReason::AtMaximum);
}

CYRTC_TEST(BitrateControllerCapsRelayedAndNarrowLinks) {
    BitrateControllerConfig config;
    config.startBitrateBps = 1'500'000;
    config.relayedMaxBitrateBps = 500'000;
    BitrateController controller(config);
    TimePoint now = Clock::now();

    LinkMetrics link;
    link.mode = ConnectionMode::Relayed;
    BitrateDecision decision = controller.update(link, 0.0, now);
    CYRTC_CHECK(decision.bitrateBps == 500'000);
    CYRTC_CHECK(decision.reason == BitrateReason::RelayedCap);

    // Hole punching succeeded: the cap goes away and the rate climbs again.
    link.mode = ConnectionMode::DirectWAN_P2P;
    now += 1s;
    decision = controller.update(link, 0.0, now);
    CYRTC_CHECK(decision.bitrateBps > 500'000);
    CYRTC_CHECK(decision.reason == BitrateReason::Increase);

    // The backend estimates 400 kbit/s available: stay within a share of it, minus the audio.
    link.estimatedBandwidthBps = 400'000;
    now += 1s;
    decision = controller.update(link, 0.0, now);
    CYRTC_CHECK(decision.reason == BitrateReason::BandwidthCap);
    CYRTC_CHECK(decision.bitrateBps == 276'000); // 400000 * 0.85 - 64000

    // Never below the floor, however narrow the link.
    link.estimatedBandwidthBps = 100'000;
    now += 1s;
    CYRTC_CHECK(controller.update(link, 0.0, now).bitrateBps == config.minBitrateBps);
}

// --- Built-in codec and frames ---------------------------------------------------------------------

CYRTC_TEST(PcmuCodecRoundTripsWithLowDistortion) {
    const std::shared_ptr<IAudioCodec> codec = createPcmuCodec();
    CYRTC_REQUIRE(codec != nullptr);
    CYRTC_CHECK(codec->info().name == "pcmu");
    const std::size_t samples = codec->info().frameSamples();
    CYRTC_CHECK(samples == 960);

    auto encoder = codec->createEncoder({});
    auto decoder = codec->createDecoder({});
    CYRTC_REQUIRE(encoder.hasValue() && decoder.hasValue());

    std::vector<float> input(samples);
    for (std::size_t i = 0; i < samples; ++i) {
        input[i] = 0.5F * static_cast<float>(
                              std::sin(2.0 * 3.14159265358979 * 440.0 * static_cast<double>(i) / 48000.0));
    }
    std::vector<std::uint8_t> payload((*encoder)->maxPayloadSize());
    const Result<std::size_t> encoded = (*encoder)->encode(input, payload);
    CYRTC_REQUIRE(encoded.hasValue());
    CYRTC_CHECK(*encoded == samples);

    std::vector<float> output(samples);
    const Result<std::size_t> decoded = (*decoder)->decode(std::span(payload).first(*encoded), output);
    CYRTC_REQUIRE(decoded.hasValue() && *decoded == samples);

    double signal = 0.0;
    double noise = 0.0;
    for (std::size_t i = 0; i < samples; ++i) {
        signal += static_cast<double>(input[i]) * input[i];
        const double error = static_cast<double>(input[i]) - output[i];
        noise += error * error;
    }
    CYRTC_CHECK(10.0 * std::log10(signal / noise) > 30.0); // Mu-law gives about 38 dB.

    // Concealment repeats the last frame, quieter each time, down to silence.
    std::vector<float> concealed(samples);
    CYRTC_REQUIRE((*decoder)->conceal(concealed).hasValue());
    const auto energy = [](const std::vector<float> &pcm) {
        return std::inner_product(pcm.begin(), pcm.end(), pcm.begin(), 0.0);
    };
    CYRTC_CHECK(energy(concealed) > 0.0 && energy(concealed) < energy(output));
    for (int i = 0; i < 10; ++i) {
        CYRTC_REQUIRE((*decoder)->conceal(concealed).hasValue());
    }
    CYRTC_CHECK(energy(concealed) == 0.0);

    // A frame of another size is refused.
    CYRTC_CHECK(!(*encoder)->encode(std::span(input).first(100), payload));
}

CYRTC_TEST(VideoFrameBufferCopiesViewsOfAnyStride) {
    // A 6x4 I420 frame with padded rows.
    constexpr int kWidth = 6;
    constexpr int kHeight = 4;
    constexpr int kStride = 10;
    std::vector<std::uint8_t> luma(kStride * kHeight, 0xEE);
    std::vector<std::uint8_t> chromaU(kStride * 2, 0xEE);
    std::vector<std::uint8_t> chromaV(kStride * 2, 0xEE);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            luma[static_cast<std::size_t>(y * kStride + x)] = static_cast<std::uint8_t>(y * 10 + x);
        }
    }
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 3; ++x) {
            chromaU[static_cast<std::size_t>(y * kStride + x)] = static_cast<std::uint8_t>(100 + y * 10 + x);
            chromaV[static_cast<std::size_t>(y * kStride + x)] = static_cast<std::uint8_t>(200 + y * 10 + x);
        }
    }

    VideoFrameView view;
    view.format = PixelFormat::I420;
    view.width = kWidth;
    view.height = kHeight;
    view.planes[0] = {luma.data(), kStride};
    view.planes[1] = {chromaU.data(), kStride};
    view.planes[2] = {chromaV.data(), kStride};
    view.timestamp = 1234;
    CYRTC_CHECK(view.isValid());

    VideoFrameBuffer buffer;
    CYRTC_REQUIRE(buffer.copyFrom(view).hasValue());
    CYRTC_CHECK(buffer.width() == kWidth && buffer.height() == kHeight &&
                buffer.format() == PixelFormat::I420);
    CYRTC_CHECK(buffer.timestamp == 1234);
    const VideoFrameView copy = buffer.view();
    CYRTC_CHECK(copy.isValid());
    CYRTC_CHECK(copy.planes[0].data[1 * copy.planes[0].stride + 2] == 12);
    CYRTC_CHECK(copy.planes[1].data[1 * copy.planes[1].stride + 2] == 112);
    CYRTC_CHECK(copy.planes[2].data[0 * copy.planes[2].stride + 1] == 201);

    // Invalid views and sizes are refused.
    view.planes[2].data = nullptr;
    CYRTC_CHECK(!view.isValid());
    CYRTC_CHECK(!buffer.copyFrom(view));
    CYRTC_CHECK(!buffer.allocate(PixelFormat::RGBA, 0, 10));
    CYRTC_CHECK(planeCount(PixelFormat::NV12) == 2 && planeRows(PixelFormat::NV12, 1, 5) == 3);
}
