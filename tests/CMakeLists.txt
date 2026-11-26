# Unit tests of CyRTC::Core: no transport, no device, no thread.
add_executable(CyRTCCoreTests CoreTests.cpp TestMain.cpp TestSupport.hpp)
target_link_libraries(CyRTCCoreTests PRIVATE CyRTC::Core)
cyrtc_set_warnings(CyRTCCoreTests)
add_test(NAME CyRTC.Core COMMAND CyRTCCoreTests)

foreach(_module Audio Video)
    if(TARGET CyRTC${_module})
        add_executable(CyRTC${_module}Tests ${_module}Tests.cpp TestMain.cpp TestSupport.hpp)
        target_link_libraries(CyRTC${_module}Tests PRIVATE CyRTC::${_module})
        cyrtc_set_warnings(CyRTC${_module}Tests)
        add_test(NAME CyRTC.${_module} COMMAND CyRTC${_module}Tests)
    endif()
endforeach()

# A private PipeWire daemon generates synthetic video; no desktop portal/device access is needed.
if(CYRTC_HAVE_PIPEWIRE AND TARGET CyRTCVideo)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    find_program(CYRTC_PIPEWIRE_EXECUTABLE pipewire)
    find_program(CYRTC_PW_DUMP_EXECUTABLE pw-dump)
    find_program(CYRTC_PW_LINK_EXECUTABLE pw-link)
    if(Python3_Interpreter_FOUND AND CYRTC_PIPEWIRE_EXECUTABLE AND CYRTC_PW_DUMP_EXECUTABLE AND CYRTC_PW_LINK_EXECUTABLE)
        add_executable(CyRTCPipeWireCaptureTest PipeWireCapture.cpp)
        target_link_libraries(CyRTCPipeWireCaptureTest PRIVATE CyRTC::Video Threads::Threads)
        cyrtc_set_warnings(CyRTCPipeWireCaptureTest)
        add_test(NAME CyRTC.PipeWire COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/run_pipewire_capture.py" $<TARGET_FILE:CyRTCPipeWireCaptureTest>)
        set_tests_properties(CyRTC.PipeWire PROPERTIES TIMEOUT 35 SKIP_RETURN_CODE 77)
    endif()
endif()

# Every public header must compile on its own. CMake generates one translation unit per header of
# the file sets; building the tests builds them too.
foreach(_target CyRTCCore CyRTCAudio CyRTCVideo)
    if(TARGET ${_target})
        set_target_properties(${_target} PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
        add_dependencies(CyRTCCoreTests ${_target}_verify_interface_header_sets)
    endif()
endforeach()

# The tests below run two peers in one process, wired through the in-memory backend of CyTransport.
if(NOT TARGET CyTransport::Loopback)
    message(STATUS "CyRTC tests: CyTransport::Loopback is not available, the integration tests are skipped")
    return()
endif()

# Signalling, datagram transport and bitrate adaptation of RtcSession, with scripted media handlers.
add_executable(CyRTCSessionTests SessionTests.cpp TestMain.cpp TestSupport.hpp TestTransport.hpp)
target_link_libraries(CyRTCSessionTests PRIVATE CyRTC::Core CyTransport::Loopback Threads::Threads)
cyrtc_set_warnings(CyRTCSessionTests)
add_test(NAME CyRTC.Session COMMAND CyRTCSessionTests)
set_tests_properties(CyRTC.Session PROPERTIES TIMEOUT 120)

# A complete audio and video call between two peers: pipelines, codecs, jitter buffers, key frames.
if(TARGET CyRTCAudio AND TARGET CyRTCVideo)
    add_executable(CyRTCCallTests CallTests.cpp TestMain.cpp TestSupport.hpp TestTransport.hpp TestCodecs.hpp)
    target_link_libraries(CyRTCCallTests PRIVATE CyRTC::CyRTC CyTransport::Loopback Threads::Threads)
    cyrtc_set_warnings(CyRTCCallTests)
    add_test(NAME CyRTC.Call COMMAND CyRTCCallTests)
    set_tests_properties(CyRTC.Call PROPERTIES TIMEOUT 180)
endif()
