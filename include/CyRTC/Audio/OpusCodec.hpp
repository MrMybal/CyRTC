#pragma once

#include <CyRTC/Core/IAudioCodec.hpp>

namespace cyrtc {
/// Whether this build links libopus. No Opus headers enter the public API.
[[nodiscard]] bool isOpusAvailable() noexcept;
/// Opus at 48 kHz mono, 20 ms, with in-band FEC and PLC. Returns null when not built in.
[[nodiscard]] std::shared_ptr<IAudioCodec> createOpusCodec();
} // namespace cyrtc
