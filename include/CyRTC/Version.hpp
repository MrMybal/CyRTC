#pragma once

/// @file Version.hpp
/// Library version. This header is the single source of truth: CMakeLists.txt parses the three
/// numeric macros below to set the project version.

#include <string_view>

#define CYRTC_VERSION_MAJOR 0
#define CYRTC_VERSION_MINOR 1
#define CYRTC_VERSION_PATCH 0

#define CYRTC_DETAIL_STRINGIFY_IMPL(x) #x
#define CYRTC_DETAIL_STRINGIFY(x) CYRTC_DETAIL_STRINGIFY_IMPL(x)

/// "MAJOR.MINOR.PATCH" as a string literal.
#define CYRTC_VERSION_STRING                                                                                 \
    CYRTC_DETAIL_STRINGIFY(CYRTC_VERSION_MAJOR)                                                              \
    "." CYRTC_DETAIL_STRINGIFY(CYRTC_VERSION_MINOR) "." CYRTC_DETAIL_STRINGIFY(CYRTC_VERSION_PATCH)

namespace cyrtc {

inline constexpr unsigned kVersionMajor = CYRTC_VERSION_MAJOR;
inline constexpr unsigned kVersionMinor = CYRTC_VERSION_MINOR;
inline constexpr unsigned kVersionPatch = CYRTC_VERSION_PATCH;
inline constexpr std::string_view kVersionString = CYRTC_VERSION_STRING;

} // namespace cyrtc
