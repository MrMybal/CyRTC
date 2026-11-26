cmake_minimum_required(VERSION 3.24...3.31)

# The version lives in one place, include/CyRTC/Version.hpp.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/include/CyRTC/Version.hpp" _cyrtc_version_lines
     REGEX "^#define CYRTC_VERSION_(MAJOR|MINOR|PATCH) +[0-9]+")
foreach(_part MAJOR MINOR PATCH)
    if(NOT "${_cyrtc_version_lines}" MATCHES "CYRTC_VERSION_${_part} +([0-9]+)")
        message(FATAL_ERROR "CYRTC_VERSION_${_part} not found in include/CyRTC/Version.hpp")
    endif()
    set(_cyrtc_version_${_part} "${CMAKE_MATCH_1}")
endforeach()

project(CyRTC
    VERSION "${_cyrtc_version_MAJOR}.${_cyrtc_version_MINOR}.${_cyrtc_version_PATCH}"
    DESCRIPTION "Real-time audio and video communication for the CyLink libraries"
    LANGUAGES CXX)

# CyRTC does not use C++20 modules. Without this, CMake 3.28+ scans every C++20 source and needs
# clang-scan-deps, which some toolchains ship separately.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# ---------------------------------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------------------------------
option(CYRTC_BUILD_AUDIO "Build CyRTC::Audio (audio pipeline, Opus, echo cancellation)" ON)
option(CYRTC_BUILD_VIDEO "Build CyRTC::Video (video pipeline, colour conversion, OpenH264, capture)" ON)
option(CYRTC_WITH_CYAUDIOCORE "Open the microphone and the loudspeaker through CyAudioCore::Devices" ON)
option(CYRTC_BUILD_CAPTURE "Build the native screen and camera capture sources of CyRTC::Video" ON)
option(CYRTC_BUILD_TESTS "Build the unit and integration tests" ${PROJECT_IS_TOP_LEVEL})
option(CYRTC_BUILD_EXAMPLES "Build the examples" ${PROJECT_IS_TOP_LEVEL})
option(CYRTC_INSTALL "Generate the install and find_package(CyRTC) rules" ${PROJECT_IS_TOP_LEVEL})
option(CYRTC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
if(APPLE AND CYRTC_BUILD_VIDEO AND CYRTC_BUILD_CAPTURE)
    enable_language(OBJCXX)
endif()
# CYRTC_WITH_OPUS, CYRTC_WITH_SPEEXDSP, CYRTC_WITH_LIBYUV, CYRTC_WITH_OPENH264 and
# CYRTC_WITH_PIPEWIRE (AUTO, ON or OFF) are declared in cmake/CyRTCThirdParty.cmake;
# CYRTC_<NAME>_SOURCE_DIR and CYRTC_USE_SIBLING_CHECKOUTS in cmake/CyRTCDependencies.cmake.

include(GNUInstallDirs)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")
include(cmake/CyRTCWarnings.cmake)
include(cmake/CyRTCDependencies.cmake)
include(cmake/CyRTCThirdParty.cmake)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)
    # Executables and shared libraries side by side, so Windows finds the DLLs without PATH changes.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------------------------------
# Dependencies of the CyLink ecosystem
# ---------------------------------------------------------------------------------------------------
cyrtc_resolve_cytransport()
if(CYRTC_BUILD_AUDIO)
    cyrtc_resolve_cydsp()
    if(CYRTC_WITH_CYAUDIOCORE)
        cyrtc_resolve_cyaudiocore()
    endif()
endif()

# ---------------------------------------------------------------------------------------------------
# CyRTC::Core: session, wire format, jitter buffers, clock, interfaces. Needs CyTransport only.
# ---------------------------------------------------------------------------------------------------
add_library(CyRTCCore STATIC
    src/Core/AudioJitterBuffer.cpp
    src/Core/BitrateController.cpp
    src/Core/ByteIo.hpp
    src/Core/MediaClock.cpp
    src/Core/Negotiation.cpp
    src/Core/Packet.cpp
    src/Core/Packetizer.cpp
    src/Core/PcmuCodec.cpp
    src/Core/RtcSession.cpp
    src/Core/Signalling.cpp
    src/Core/Signalling.hpp
    src/Core/VideoFrame.cpp
    src/Core/VideoJitterBuffer.cpp)
add_library(CyRTC::Core ALIAS CyRTCCore)
target_sources(CyRTCCore PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/CyRTC/CyRTC.hpp
        include/CyRTC/Version.hpp
        include/CyRTC/Core/BitrateController.hpp
        include/CyRTC/Core/IAudioCodec.hpp
        include/CyRTC/Core/IEchoCanceller.hpp
        include/CyRTC/Core/IVideoCaptureSource.hpp
        include/CyRTC/Core/IVideoCodec.hpp
        include/CyRTC/Core/JitterBuffer.hpp
        include/CyRTC/Core/MediaClock.hpp
        include/CyRTC/Core/Negotiation.hpp
        include/CyRTC/Core/Packet.hpp
        include/CyRTC/Core/Packetizer.hpp
        include/CyRTC/Core/Result.hpp
        include/CyRTC/Core/RtcSession.hpp
        include/CyRTC/Core/Types.hpp
        include/CyRTC/Core/VideoFrame.hpp)
target_link_libraries(CyRTCCore
    PUBLIC CyTransport::CyTransport
    PRIVATE Threads::Threads)
cyrtc_configure_library(CyRTCCore Core)

# ---------------------------------------------------------------------------------------------------
# CyRTC::Audio: microphone to network and network to loudspeaker.
# ---------------------------------------------------------------------------------------------------
if(CYRTC_BUILD_AUDIO)
    cyrtc_resolve_opus()
    cyrtc_resolve_speexdsp()

    add_library(CyRTCAudio STATIC
        src/Audio/AudioPipeline.cpp
        src/Audio/EchoCanceller.cpp
        src/Audio/OpusCodec.cpp)
    add_library(CyRTC::Audio ALIAS CyRTCAudio)
    target_sources(CyRTCAudio PUBLIC
        FILE_SET HEADERS
        BASE_DIRS include
        FILES
            include/CyRTC/Audio/AudioPipeline.hpp
            include/CyRTC/Audio/EchoCanceller.hpp
            include/CyRTC/Audio/OpusCodec.hpp)
    # CyDSP is PUBLIC: AudioPipeline.hpp exchanges cydsp::AudioBlock with the application.
    target_link_libraries(CyRTCAudio
        PUBLIC CyRTC::Core CyDSP::CyDSP
        PRIVATE Threads::Threads)
    cyrtc_configure_library(CyRTCAudio Audio)

    if(CYRTC_WITH_CYAUDIOCORE)
        target_sources(CyRTCAudio PRIVATE src/Audio/AudioDeviceBridge.cpp src/Audio/AudioDeviceBridge.hpp)
        # PRIVATE: no CyAudioCore type appears in a CyRTC header.
        target_link_libraries(CyRTCAudio PRIVATE CyAudioCore::Devices CyAudioCore::Core)
    endif()
    if(CYRTC_HAVE_OPUS)
        cyrtc_link_third_party(CyRTCAudio "${CYRTC_OPUS_TARGET}" "${CYRTC_OPUS_FROM_SOURCE}")
    endif()
    if(CYRTC_HAVE_SPEEXDSP)
        cyrtc_link_third_party(CyRTCAudio "${CYRTC_SPEEXDSP_TARGET}" OFF)
    endif()
    target_compile_definitions(CyRTCAudio PRIVATE
        CYRTC_HAVE_CYAUDIOCORE=$<BOOL:${CYRTC_WITH_CYAUDIOCORE}>
        CYRTC_HAVE_OPUS=$<BOOL:${CYRTC_HAVE_OPUS}>
        CYRTC_HAVE_SPEEXDSP=$<BOOL:${CYRTC_HAVE_SPEEXDSP}>)
endif()

# ---------------------------------------------------------------------------------------------------
# CyRTC::Video: capture to network and network to decoded frames.
# ---------------------------------------------------------------------------------------------------
if(CYRTC_BUILD_VIDEO)
    cyrtc_resolve_libyuv()
    cyrtc_resolve_openh264()
    cyrtc_resolve_pipewire()

    add_library(CyRTCVideo STATIC
        src/Video/ColorConverter.cpp
        src/Video/OpenH264Codec.cpp
        src/Video/VideoPipeline.cpp
        src/Video/capture/Capture.cpp
        src/Video/capture/CaptureBackend.hpp)
    add_library(CyRTC::Video ALIAS CyRTCVideo)
    target_sources(CyRTCVideo PUBLIC
        FILE_SET HEADERS
        BASE_DIRS include
        FILES
            include/CyRTC/Video/Capture.hpp
            include/CyRTC/Video/ColorConverter.hpp
            include/CyRTC/Video/OpenH264Codec.hpp
            include/CyRTC/Video/VideoPipeline.hpp)
    target_link_libraries(CyRTCVideo
        PUBLIC CyRTC::Core
        PRIVATE Threads::Threads)
    cyrtc_configure_library(CyRTCVideo Video)

    if(CYRTC_HAVE_LIBYUV)
        cyrtc_link_third_party(CyRTCVideo "${CYRTC_LIBYUV_TARGET}" "${CYRTC_LIBYUV_FROM_SOURCE}")
    endif()
    if(CYRTC_HAVE_OPENH264)
        cyrtc_link_third_party(CyRTCVideo "${CYRTC_OPENH264_TARGET}" OFF)
    endif()
    target_compile_definitions(CyRTCVideo PRIVATE
        CYRTC_HAVE_LIBYUV=$<BOOL:${CYRTC_HAVE_LIBYUV}>
        CYRTC_HAVE_OPENH264=$<BOOL:${CYRTC_HAVE_OPENH264}>
        CYRTC_HAVE_PIPEWIRE=$<BOOL:${CYRTC_HAVE_PIPEWIRE}>)

    # Native capture backends. Each platform directory implements src/Video/capture/CaptureBackend.hpp;
    # NullCapture.cpp does when there is no backend. Operating-system headers stay in those files.
    include(cmake/CyRTCCapture.cmake)
    cyrtc_add_capture_backend(CyRTCVideo)
endif()

# ---------------------------------------------------------------------------------------------------
# CyRTC::CyRTC: every module that was built.
# ---------------------------------------------------------------------------------------------------
add_library(CyRTC INTERFACE)
add_library(CyRTC::CyRTC ALIAS CyRTC)
target_link_libraries(CyRTC INTERFACE CyRTC::Core)
foreach(_module Audio Video)
    if(TARGET CyRTC${_module})
        target_link_libraries(CyRTC INTERFACE CyRTC::${_module})
    endif()
endforeach()

# ---------------------------------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------------------------------
message(STATUS "CyRTC ${PROJECT_VERSION}")
message(STATUS "  CyRTC::Core    yes")
if(CYRTC_BUILD_AUDIO)
    message(STATUS "  CyRTC::Audio   yes  (devices: ${CYRTC_WITH_CYAUDIOCORE}, Opus: ${CYRTC_HAVE_OPUS}, SpeexDSP: ${CYRTC_HAVE_SPEEXDSP})")
else()
    message(STATUS "  CyRTC::Audio   no")
endif()
if(CYRTC_BUILD_VIDEO)
    message(STATUS "  CyRTC::Video   yes  (libyuv: ${CYRTC_HAVE_LIBYUV}, OpenH264: ${CYRTC_HAVE_OPENH264}, capture: ${CYRTC_CAPTURE_BACKEND})")
else()
    message(STATUS "  CyRTC::Video   no")
endif()

# ---------------------------------------------------------------------------------------------------
# Tests and examples
# ---------------------------------------------------------------------------------------------------
if(CYRTC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(CYRTC_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

# ---------------------------------------------------------------------------------------------------
# Install and package: find_package(CyRTC CONFIG REQUIRED [COMPONENTS Audio Video])
# ---------------------------------------------------------------------------------------------------
if(CYRTC_INSTALL)
    include(CMakePackageConfigHelpers)
    set(_cyrtc_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/CyRTC")

    set(_cyrtc_install_targets CyRTC CyRTCCore)
    foreach(_module Audio Video)
        if(TARGET CyRTC${_module})
            list(APPEND _cyrtc_install_targets CyRTC${_module})
        endif()
    endforeach()
    install(TARGETS ${_cyrtc_install_targets}
        EXPORT CyRTCTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(EXPORT CyRTCTargets
        NAMESPACE CyRTC::
        DESTINATION "${_cyrtc_cmake_dir}")

    # What CyRTCConfig.cmake must find again for the static archives to link.
    set(CYRTC_PACKAGE_AUDIO ${CYRTC_BUILD_AUDIO})
    set(CYRTC_PACKAGE_VIDEO ${CYRTC_BUILD_VIDEO})
    set(CYRTC_PACKAGE_CYAUDIOCORE OFF)
    set(CYRTC_PACKAGE_OPUS OFF)
    set(CYRTC_PACKAGE_SPEEXDSP OFF)
    set(CYRTC_PACKAGE_LIBYUV OFF)
    set(CYRTC_PACKAGE_OPENH264 OFF)
    set(CYRTC_PACKAGE_PIPEWIRE OFF)
    if(CYRTC_BUILD_AUDIO)
        set(CYRTC_PACKAGE_CYAUDIOCORE ${CYRTC_WITH_CYAUDIOCORE})
        if(CYRTC_HAVE_OPUS)
            set(CYRTC_PACKAGE_OPUS ON)
        endif()
        set(CYRTC_PACKAGE_SPEEXDSP ${CYRTC_HAVE_SPEEXDSP})
    endif()
    if(CYRTC_BUILD_VIDEO)
        if(CYRTC_HAVE_LIBYUV)
            set(CYRTC_PACKAGE_LIBYUV ON)
        endif()
        set(CYRTC_PACKAGE_OPENH264 ${CYRTC_HAVE_OPENH264})
        set(CYRTC_PACKAGE_PIPEWIRE ${CYRTC_HAVE_PIPEWIRE})
    endif()

    configure_package_config_file(cmake/CyRTCConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/CyRTCConfig.cmake"
        INSTALL_DESTINATION "${_cyrtc_cmake_dir}")
    # 0.x: a minor version may break the API, so only the same minor is compatible.
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/CyRTCConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMinorVersion)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/CyRTCConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/CyRTCConfigVersion.cmake"
        cmake/FindOpus.cmake
        cmake/FindSpeexDSP.cmake
        cmake/FindLibyuv.cmake
        cmake/FindOpenH264.cmake
        DESTINATION "${_cyrtc_cmake_dir}")
    install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/CyRTC")
    install(DIRECTORY third_party/licenses DESTINATION "${CMAKE_INSTALL_DATADIR}/CyRTC")
    install(DIRECTORY Documentation DESTINATION "${CMAKE_INSTALL_DATADIR}/CyRTC"
            PATTERN ".gitkeep" EXCLUDE)
endif()
