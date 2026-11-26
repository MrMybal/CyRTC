# Third-party codecs and helpers. All of them are optional and all of them are permissive:
#
#   Opus       BSD-3-Clause   audio codec of CyRTC::Audio          CYRTC_WITH_OPUS
#   SpeexDSP   BSD-3-Clause   alternative echo canceller           CYRTC_WITH_SPEEXDSP
#   libyuv     BSD-3-Clause   colour conversion and scaling        CYRTC_WITH_LIBYUV
#   OpenH264   BSD-2-Clause   software H.264 encoder and decoder   CYRTC_WITH_OPENH264
#   PipeWire   MIT            Linux screen capture                 CYRTC_WITH_PIPEWIRE
#
# Each CYRTC_WITH_<X> option takes AUTO (use the library when it is found), ON (fail when it is not
# found) or OFF. A library is found as an existing target, in <X>_SOURCE_DIR (Opus and libyuv, which
# ship a CMake build), or through find_package(). Nothing is downloaded.
#
# Results: CYRTC_HAVE_<X> (ON/OFF), CYRTC_<X>_TARGET (what to link) and CYRTC_<X>_FROM_SOURCE.

function(_cyrtc_tristate name description)
    set(${name} "AUTO" CACHE STRING "${description} (AUTO, ON or OFF)")
    set_property(CACHE ${name} PROPERTY STRINGS AUTO ON OFF)
    string(TOUPPER "${${name}}" _value)
    if(_value MATCHES "^(ON|TRUE|YES|1)$")
        set(_value ON)
    elseif(_value MATCHES "^(OFF|FALSE|NO|0)$")
        set(_value OFF)
    elseif(NOT _value STREQUAL "AUTO")
        message(FATAL_ERROR "${name}=${${name}}: expected AUTO, ON or OFF")
    endif()
    set(${name}_MODE "${_value}" PARENT_SCOPE)
endfunction()

_cyrtc_tristate(CYRTC_WITH_OPUS "Opus audio codec")
_cyrtc_tristate(CYRTC_WITH_SPEEXDSP "SpeexDSP echo canceller backend")
_cyrtc_tristate(CYRTC_WITH_LIBYUV "libyuv colour conversion and scaling")
_cyrtc_tristate(CYRTC_WITH_OPENH264 "OpenH264 software video codec")
_cyrtc_tristate(CYRTC_WITH_PIPEWIRE "PipeWire screen capture (Linux)")

set(CYRTC_OPUS_SOURCE_DIR "" CACHE PATH "Opus source checkout (built with add_subdirectory)")
set(CYRTC_LIBYUV_SOURCE_DIR "" CACHE PATH "libyuv source checkout (built with add_subdirectory)")
set(CYRTC_OPENH264_ROOT "" CACHE PATH "OpenH264 prefix: include/wels/codec_api.h and the library")
set(CYRTC_SPEEXDSP_ROOT "" CACHE PATH "SpeexDSP prefix: include/speex/speex_echo.h and the library")

# Reports the outcome of one lookup and enforces ON.
macro(_cyrtc_third_party_result name mode found)
    if(${found})
        set(CYRTC_HAVE_${name} ON)
    else()
        set(CYRTC_HAVE_${name} OFF)
        if("${mode}" STREQUAL "ON")
            message(FATAL_ERROR
                "CYRTC_WITH_${name}=ON but the library was not found. Point CMAKE_PREFIX_PATH at it, "
                "set the matching CYRTC_*_SOURCE_DIR or CYRTC_*_ROOT, or use AUTO/OFF.")
        endif()
    endif()
endmacro()

# --- Opus ------------------------------------------------------------------------------------------
macro(cyrtc_resolve_opus)
    set(CYRTC_OPUS_FROM_SOURCE OFF)
    set(CYRTC_OPUS_TARGET "")
    set(_cyrtc_found OFF)
    if(NOT CYRTC_WITH_OPUS_MODE STREQUAL "OFF")
        if(TARGET Opus::opus)
            set(_cyrtc_found ON)
        elseif(CYRTC_OPUS_SOURCE_DIR)
            if(NOT EXISTS "${CYRTC_OPUS_SOURCE_DIR}/CMakeLists.txt")
                message(FATAL_ERROR "CYRTC_OPUS_SOURCE_DIR=${CYRTC_OPUS_SOURCE_DIR} has no CMakeLists.txt")
            endif()
            set(OPUS_BUILD_SHARED_LIBRARY OFF)
            set(OPUS_BUILD_TESTING OFF)
            set(OPUS_BUILD_PROGRAMS OFF)
            set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF)
            set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF)
            add_subdirectory("${CYRTC_OPUS_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/opus" EXCLUDE_FROM_ALL)
            if(NOT TARGET Opus::opus)
                add_library(Opus::opus ALIAS opus)
            endif()
            set(CYRTC_OPUS_FROM_SOURCE ON)
            set(_cyrtc_found ON)
        else()
            find_package(Opus QUIET)
            if(TARGET Opus::opus)
                set(_cyrtc_found ON)
            endif()
        endif()
        if(_cyrtc_found)
            set(CYRTC_OPUS_TARGET Opus::opus)
        endif()
    endif()
    _cyrtc_third_party_result(OPUS "${CYRTC_WITH_OPUS_MODE}" _cyrtc_found)
endmacro()

# --- SpeexDSP --------------------------------------------------------------------------------------
macro(cyrtc_resolve_speexdsp)
    set(CYRTC_SPEEXDSP_TARGET "")
    set(_cyrtc_found OFF)
    if(NOT CYRTC_WITH_SPEEXDSP_MODE STREQUAL "OFF")
        if(NOT TARGET SpeexDSP::SpeexDSP)
            find_package(SpeexDSP QUIET)
        endif()
        if(TARGET SpeexDSP::SpeexDSP)
            set(_cyrtc_found ON)
            set(CYRTC_SPEEXDSP_TARGET SpeexDSP::SpeexDSP)
        endif()
    endif()
    _cyrtc_third_party_result(SPEEXDSP "${CYRTC_WITH_SPEEXDSP_MODE}" _cyrtc_found)
endmacro()

# --- libyuv ----------------------------------------------------------------------------------------
macro(cyrtc_resolve_libyuv)
    set(CYRTC_LIBYUV_FROM_SOURCE OFF)
    set(CYRTC_LIBYUV_TARGET "")
    set(_cyrtc_found OFF)
    if(NOT CYRTC_WITH_LIBYUV_MODE STREQUAL "OFF")
        if(TARGET Libyuv::Libyuv)
            set(_cyrtc_found ON)
        elseif(CYRTC_LIBYUV_SOURCE_DIR)
            if(NOT EXISTS "${CYRTC_LIBYUV_SOURCE_DIR}/CMakeLists.txt")
                message(FATAL_ERROR "CYRTC_LIBYUV_SOURCE_DIR=${CYRTC_LIBYUV_SOURCE_DIR} has no CMakeLists.txt")
            endif()
            add_subdirectory("${CYRTC_LIBYUV_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/libyuv" EXCLUDE_FROM_ALL)
            # The upstream build names its static library target "yuv" and exports no include path.
            add_library(cyrtc_libyuv INTERFACE)
            target_link_libraries(cyrtc_libyuv INTERFACE yuv)
            target_include_directories(cyrtc_libyuv SYSTEM INTERFACE "${CYRTC_LIBYUV_SOURCE_DIR}/include")
            add_library(Libyuv::Libyuv ALIAS cyrtc_libyuv)
            set(CYRTC_LIBYUV_FROM_SOURCE ON)
            set(_cyrtc_found ON)
        else()
            find_package(Libyuv QUIET)
            if(TARGET Libyuv::Libyuv)
                set(_cyrtc_found ON)
            endif()
        endif()
        if(_cyrtc_found)
            set(CYRTC_LIBYUV_TARGET Libyuv::Libyuv)
        endif()
    endif()
    _cyrtc_third_party_result(LIBYUV "${CYRTC_WITH_LIBYUV_MODE}" _cyrtc_found)
endmacro()

# --- OpenH264 --------------------------------------------------------------------------------------
macro(cyrtc_resolve_openh264)
    set(CYRTC_OPENH264_TARGET "")
    set(_cyrtc_found OFF)
    if(NOT CYRTC_WITH_OPENH264_MODE STREQUAL "OFF")
        if(NOT TARGET OpenH264::OpenH264)
            find_package(OpenH264 QUIET)
        endif()
        if(TARGET OpenH264::OpenH264)
            set(_cyrtc_found ON)
            set(CYRTC_OPENH264_TARGET OpenH264::OpenH264)
        endif()
    endif()
    _cyrtc_third_party_result(OPENH264 "${CYRTC_WITH_OPENH264_MODE}" _cyrtc_found)
endmacro()

# --- PipeWire (Linux desktop only) -----------------------------------------------------------------
macro(cyrtc_resolve_pipewire)
    set(CYRTC_PIPEWIRE_TARGET "")
    set(_cyrtc_found OFF)
    if(NOT CYRTC_WITH_PIPEWIRE_MODE STREQUAL "OFF" AND UNIX AND NOT APPLE AND NOT ANDROID)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(CYRTC_PIPEWIRE QUIET IMPORTED_TARGET libpipewire-0.3)
            if(TARGET PkgConfig::CYRTC_PIPEWIRE)
                set(_cyrtc_found ON)
                set(CYRTC_PIPEWIRE_TARGET PkgConfig::CYRTC_PIPEWIRE)
            endif()
        endif()
    endif()
    if(UNIX AND NOT APPLE AND NOT ANDROID)
        _cyrtc_third_party_result(PIPEWIRE "${CYRTC_WITH_PIPEWIRE_MODE}" _cyrtc_found)
    else()
        set(CYRTC_HAVE_PIPEWIRE OFF)
    endif()
endmacro()

# Links a third-party library into a CyRTC static library without exposing it to consumers.
#
# A source checkout is a build-tree dependency. Its installed equivalent is found again by
# CyRTCConfig.cmake, so consumers always inherit the static archive's complete link interface.
function(cyrtc_link_third_party target dependency from_source)
    if(from_source)
        target_link_libraries(${target} PRIVATE
            $<BUILD_INTERFACE:${dependency}> $<INSTALL_INTERFACE:${dependency}>)
    else()
        target_link_libraries(${target} PRIVATE ${dependency})
    endif()
endfunction()
