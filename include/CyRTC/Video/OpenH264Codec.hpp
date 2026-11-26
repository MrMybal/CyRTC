#pragma once

#include <CyRTC/Core/IVideoCodec.hpp>

namespace cyrtc {
[[nodiscard]] bool isOpenH264Available() noexcept;
/// Returns null when OpenH264 was disabled or unavailable. Implementation and SDK are private.
[[nodiscard]] std::shared_ptr<IVideoCodec> createOpenH264Codec();
} // namespace cyrtc
