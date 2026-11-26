#include <CyRTC/Core/Packetizer.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace cyrtc {

// ---------------------------------------------------------------------------------------------------
// FramePacketizer
// ---------------------------------------------------------------------------------------------------

Result<std::size_t> FramePacketizer::packetize(const FrameDescriptor &frame,
                                               std::span<const std::uint8_t> payload,
                                               std::size_t maxDatagramSize, const PacketSink &sink) {
    if (!sink || maxDatagramSize <= kMaxPacketHeaderSize) {
        return maxDatagramSize <= kMaxPacketHeaderSize ? RtcError::MessageTooLarge
                                                       : RtcError::InvalidArgument;
    }

    PacketHeader header;
    header.kind = frame.kind;
    header.payloadType = frame.payloadType;
    header.keyFrame = frame.keyFrame;
    header.timestamp = frame.timestamp;
    header.frameNumber = frame.frameNumber;

    const auto emit = [&](std::span<const std::uint8_t> chunk) -> bool {
        header.sequence = sequence_++;
        scratch_.resize(header.size() + chunk.size());
        const std::size_t offset = writePacketHeader(header, scratch_);
        if (!chunk.empty()) {
            std::memcpy(scratch_.data() + offset, chunk.data(), chunk.size());
        }
        return sink(scratch_);
    };

    // The common case for audio: the whole frame in one datagram, with the short header.
    if (payload.size() + kPacketHeaderSize <= maxDatagramSize) {
        header.fragmented = false;
        if (!emit(payload)) {
            return RtcError::TransportFailure;
        }
        return std::size_t{1};
    }

    const std::size_t room = maxDatagramSize - kMaxPacketHeaderSize;
    const std::size_t count = (payload.size() + room - 1) / room;
    if (count > 0xFFFFU) {
        return RtcError::MessageTooLarge;
    }
    // Fragments of equal size rather than full ones followed by a small remainder: on a link that
    // drops the largest datagrams first, no fragment is more exposed than the others.
    const std::size_t chunkSize = (payload.size() + count - 1) / count;

    header.fragmented = true;
    header.fragmentCount = static_cast<std::uint16_t>(count);
    std::size_t offset = 0;
    for (std::size_t index = 0; index < count; ++index) {
        const std::size_t length = std::min(chunkSize, payload.size() - offset);
        header.fragmentIndex = static_cast<std::uint16_t>(index);
        if (!emit(payload.subspan(offset, length))) {
            return RtcError::TransportFailure;
        }
        offset += length;
    }
    return count;
}

// ---------------------------------------------------------------------------------------------------
// FrameAssembler
// ---------------------------------------------------------------------------------------------------

namespace {

/// How many delivered frame numbers are remembered to reject late duplicates.
constexpr std::size_t kCompletedMemory = 64;

} // namespace

FrameAssembler::FrameAssembler(const FrameAssemblerConfig &config) : config_(config) {
    config_.maxPendingFrames = std::max<std::size_t>(config_.maxPendingFrames, 1);
    recentlyCompleted_.reserve(kCompletedMemory);
}

bool FrameAssembler::wasCompleted(std::int64_t frameNumber) const noexcept {
    return std::find(recentlyCompleted_.begin(), recentlyCompleted_.end(), frameNumber) !=
           recentlyCompleted_.end();
}

void FrameAssembler::rememberCompleted(std::int64_t frameNumber) {
    if (recentlyCompleted_.size() < kCompletedMemory) {
        recentlyCompleted_.push_back(frameNumber);
    } else {
        recentlyCompleted_[recentCursor_] = frameNumber;
        recentCursor_ = (recentCursor_ + 1) % kCompletedMemory;
    }
}

void FrameAssembler::recycle(Pending &&pending) {
    // Fragment buffers are reused: a video stream reassembles the same number of similar-sized
    // fragments over and over.
    constexpr std::size_t kPoolLimit = 256;
    for (std::vector<std::uint8_t> &fragment : pending.fragments) {
        if (fragment.capacity() != 0 && fragmentPool_.size() < kPoolLimit) {
            fragment.clear();
            fragmentPool_.push_back(std::move(fragment));
        }
    }
}

void FrameAssembler::expire(TimePoint now) {
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (now - it->second.lastActivity > config_.timeout) {
            ++stats_.framesDropped;
            recycle(std::move(it->second));
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
}

const AssembledFrame *FrameAssembler::push(const PacketView &packet, TimePoint now) {
    const PacketHeader &header = packet.header;
    // push() is public and can also receive a view assembled by an application, without parsePacket.
    if (packet.payload.size() > config_.maxFrameBytes ||
        (header.fragmented && (header.fragmentCount == 0 || header.fragmentIndex >= header.fragmentCount ||
                               packet.payload.empty() || header.fragmentCount > config_.maxFrameBytes))) {
        ++stats_.malformedPackets;
        return nullptr;
    }
    const std::int64_t frameNumber = frameNumbers_.unwrap(header.frameNumber);
    expire(now);

    if (wasCompleted(frameNumber)) {
        ++stats_.duplicatePackets;
        return nullptr;
    }

    const auto deliver = [&](const PacketHeader &first) -> const AssembledFrame * {
        completed_.kind = first.kind;
        completed_.payloadType = first.payloadType;
        completed_.keyFrame = first.keyFrame;
        completed_.timestamp = first.timestamp;
        completed_.frameNumber = first.frameNumber;
        completed_.extendedFrameNumber = frameNumber;
        completed_.payload = completedBytes_;
        rememberCompleted(frameNumber);
        ++stats_.framesCompleted;
        return &completed_;
    };

    if (!header.fragmented) {
        // The payload is copied because the datagram it points into dies with the transport
        // callback, while the returned frame is promised until the next push().
        completedBytes_.assign(packet.payload.begin(), packet.payload.end());
        return deliver(header);
    }

    auto it = pending_.find(frameNumber);
    if (it == pending_.end()) {
        if (static_cast<std::size_t>(header.fragmentCount) * packet.payload.size() > config_.maxFrameBytes) {
            ++stats_.malformedPackets;
            return nullptr;
        }
        while (pending_.size() >= config_.maxPendingFrames) {
            // The oldest incomplete frame makes room: newer frames are completing around it, so
            // its missing fragments are most likely lost.
            ++stats_.framesDropped;
            recycle(std::move(pending_.begin()->second));
            pending_.erase(pending_.begin());
        }
        Pending fresh;
        fresh.first = header;
        fresh.fragments.resize(header.fragmentCount);
        fresh.received.assign(header.fragmentCount, false);
        it = pending_.emplace(frameNumber, std::move(fresh)).first;
    }

    Pending &pending = it->second;
    if (header.fragmentCount != pending.first.fragmentCount || header.kind != pending.first.kind ||
        header.timestamp != pending.first.timestamp || header.payloadType != pending.first.payloadType ||
        header.keyFrame != pending.first.keyFrame) {
        ++stats_.malformedPackets;
        return nullptr;
    }
    pending.lastActivity = now;
    if (pending.received[header.fragmentIndex]) {
        ++stats_.duplicatePackets;
        return nullptr;
    }
    if (pending.bytes + packet.payload.size() > config_.maxFrameBytes) {
        ++stats_.malformedPackets;
        recycle(std::move(pending));
        pending_.erase(it);
        return nullptr;
    }

    std::vector<std::uint8_t> &slot = pending.fragments[header.fragmentIndex];
    if (!fragmentPool_.empty()) {
        slot = std::move(fragmentPool_.back());
        fragmentPool_.pop_back();
    }
    slot.assign(packet.payload.begin(), packet.payload.end());
    pending.received[header.fragmentIndex] = true;
    pending.bytes += packet.payload.size();
    ++pending.receivedCount;
    if (pending.receivedCount < pending.fragments.size()) {
        return nullptr;
    }

    completedBytes_.clear();
    completedBytes_.reserve(pending.bytes);
    for (const std::vector<std::uint8_t> &fragment : pending.fragments) {
        completedBytes_.insert(completedBytes_.end(), fragment.begin(), fragment.end());
    }
    const PacketHeader first = pending.first;
    recycle(std::move(pending));
    pending_.erase(it);
    return deliver(first);
}

void FrameAssembler::reset() {
    for (auto &entry : pending_) {
        recycle(std::move(entry.second));
    }
    pending_.clear();
    recentlyCompleted_.clear();
    recentCursor_ = 0;
    frameNumbers_.reset();
}

} // namespace cyrtc
