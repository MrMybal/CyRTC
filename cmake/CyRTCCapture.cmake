# Selects the native capture backend of CyRTC::Video and adds its sources and system libraries.
#
#   Windows   DXGI desktop duplication, Windows Graphics Capture, Media Foundation
#   Linux     V4L2, and PipeWire when libpipewire-0.3 is available
#   Apple     ScreenCaptureKit (macOS 12.3+), AVFoundation
#   Android   Camera2 NDK, image reader fed by a MediaProjection virtual display
#   other, or CYRTC_BUILD_CAPTURE=OFF: no backend; the factories return NotSupported
#
# Sets CYRTC_CAPTURE_BACKEND in the caller's scope, for the configuration summary.
function(cyrtc_add_capture_backend target)
    set(_dir "${PROJECT_SOURCE_DIR}/src/Video/capture")
    set(_backend "none")

    if(NOT CYRTC_BUILD_CAPTURE)
        target_sources(${target} PRIVATE "${_dir}/NullCapture.cpp")
    elseif(WIN32)
        set(_backend "windows")
        target_sources(${target} PRIVATE
            "${_dir}/windows/WindowsCapture.cpp"
            "${_dir}/windows/WindowsCaptureCommon.hpp"
            "${_dir}/windows/DxgiScreenSource.cpp"
            "${_dir}/windows/DxgiScreenSource.hpp"
            "${_dir}/windows/WgcWindowSource.cpp"
            "${_dir}/windows/WgcWindowSource.hpp"
            "${_dir}/windows/MediaFoundationCamera.cpp"
            "${_dir}/windows/MediaFoundationCamera.hpp")
        target_link_libraries(${target} PRIVATE
            d3d11 dxgi dxguid mfplat mf mfreadwrite mfuuid ole32 oleaut32 user32 gdi32 dwmapi windowsapp)
        # C++/WinRT uses 128-bit compare/exchange, part of the Windows x64 hardware baseline.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$")
            if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                set_property(SOURCE "${_dir}/windows/WgcWindowSource.cpp" APPEND PROPERTY COMPILE_OPTIONS /clang:-mcx16)
            else()
                set_property(SOURCE "${_dir}/windows/WgcWindowSource.cpp" APPEND PROPERTY COMPILE_OPTIONS -mcx16)
            endif()
        endif()
    elseif(ANDROID)
        set(_backend "android")
        target_sources(${target} PRIVATE
            "${_dir}/android/AndroidCapture.cpp"
            "${_dir}/android/Camera2Source.cpp"
            "${_dir}/android/Camera2Source.hpp"
            "${_dir}/android/MediaProjectionSource.cpp"
            "${_dir}/android/MediaProjectionSource.hpp"
            "${_dir}/android/NdkSupport.hpp")
        # libandroid is not needed here: only the host calls ANativeWindow_toSurface().
        target_link_libraries(${target} PRIVATE camera2ndk mediandk log)
    elseif(APPLE)
        set(_backend "apple")
        set_target_properties(${target} PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES
            OBJCXX_EXTENSIONS OFF)
        set(_sources
            "${_dir}/apple/AppleCapture.mm"
            "${_dir}/apple/ScreenCaptureKitSource.mm"
            "${_dir}/apple/AvFoundationCamera.mm")
        target_sources(${target} PRIVATE ${_sources}
            "${_dir}/apple/ScreenCaptureKitSource.hpp"
            "${_dir}/apple/AvFoundationCamera.hpp")
        set_source_files_properties(${_sources} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_link_libraries(${target} PRIVATE
            "-framework Foundation" "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo")
        if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
            target_link_libraries(${target} PRIVATE
                "-framework CoreGraphics")
            target_link_options(${target} INTERFACE "SHELL:-weak_framework ScreenCaptureKit")
        endif()
    elseif(UNIX)
        set(_backend "linux (V4L2")
        target_sources(${target} PRIVATE
            "${_dir}/linux/LinuxCapture.cpp"
            "${_dir}/linux/V4l2Camera.cpp"
            "${_dir}/linux/V4l2Camera.hpp"
            "${_dir}/linux/PipeWireScreen.cpp"
            "${_dir}/linux/PipeWireScreen.hpp")
        if(CYRTC_HAVE_PIPEWIRE)
            target_link_libraries(${target} PRIVATE ${CYRTC_PIPEWIRE_TARGET})
            string(APPEND _backend ", PipeWire")
        endif()
        string(APPEND _backend ")")
    else()
        target_sources(${target} PRIVATE "${_dir}/NullCapture.cpp")
    endif()

    set(CYRTC_CAPTURE_BACKEND "${_backend}" PARENT_SCOPE)
endfunction()
