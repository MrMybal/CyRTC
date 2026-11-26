# Resolution of the CyLink libraries CyRTC is built on: CyTransport, CyDSP and CyAudioCore.
#
# Each one is looked up in this order:
#   1. its targets already exist, because a parent project added the library: they are used as is;
#   2. CYRTC_<NAME>_SOURCE_DIR names a source checkout: it is added with add_subdirectory();
#   3. CYRTC_USE_SIBLING_CHECKOUTS is ON and a checkout sits next to this repository
#      (../CyTransport, ../CyDSP, ../CyAudioCore): same as 2;
#   4. find_package(<Name> CONFIG REQUIRED), with CMAKE_PREFIX_PATH pointing at an install prefix.
#
# Configuration never downloads anything.

set(CYRTC_CYTRANSPORT_SOURCE_DIR "" CACHE PATH
    "CyTransport source checkout. Empty: sibling ../CyTransport when allowed, otherwise find_package")
set(CYRTC_CYDSP_SOURCE_DIR "" CACHE PATH
    "CyDSP source checkout. Empty: sibling ../CyDSP when allowed, otherwise find_package")
set(CYRTC_CYAUDIOCORE_SOURCE_DIR "" CACHE PATH
    "CyAudioCore source checkout. Empty: sibling ../CyAudioCore when allowed, otherwise find_package")
option(CYRTC_USE_SIBLING_CHECKOUTS
    "Use the CyTransport, CyDSP and CyAudioCore checkouts next to this repository when they exist"
    ${PROJECT_IS_TOP_LEVEL})

# Sets <out_var> to the checkout to build <name> from, or to an empty string.
function(_cyrtc_locate_checkout out_var name)
    string(TOUPPER "${name}" _upper)
    set(_dir "${CYRTC_${_upper}_SOURCE_DIR}")
    if(_dir)
        get_filename_component(_dir "${_dir}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
        if(NOT EXISTS "${_dir}/CMakeLists.txt")
            message(FATAL_ERROR
                "CYRTC_${_upper}_SOURCE_DIR=${_dir} does not contain a CMakeLists.txt")
        endif()
    elseif(CYRTC_USE_SIBLING_CHECKOUTS AND EXISTS "${PROJECT_SOURCE_DIR}/../${name}/CMakeLists.txt")
        get_filename_component(_dir "${PROJECT_SOURCE_DIR}/../${name}" ABSOLUTE)
    endif()
    set(${out_var} "${_dir}" PARENT_SCOPE)
endfunction()

# --- CyTransport: the transport contract (header-only) and, for tests, its loopback backend --------
function(cyrtc_resolve_cytransport)
    if(TARGET CyTransport::CyTransport)
        message(STATUS "CyRTC dependency: CyTransport (existing target)")
        return()
    endif()
    _cyrtc_locate_checkout(_dir CyTransport)
    if(_dir)
        # Normal variables take precedence over the option() defaults of the subproject (CMP0077).
        set(CYTRANSPORT_BUILD_TESTS OFF)
        set(CYTRANSPORT_BUILD_EXAMPLES OFF)
        set(CYTRANSPORT_INSTALL ${CYRTC_INSTALL})
        if(CYRTC_BUILD_TESTS OR CYRTC_BUILD_EXAMPLES)
            set(CYTRANSPORT_BUILD_LOOPBACK ON)
        endif()
        add_subdirectory("${_dir}" "${CMAKE_BINARY_DIR}/_deps/cytransport")
        message(STATUS "CyRTC dependency: CyTransport (source: ${_dir})")
    else()
        find_package(CyTransport 0.1 CONFIG REQUIRED)
        message(STATUS "CyRTC dependency: CyTransport ${CyTransport_VERSION} (package: ${CyTransport_DIR})")
    endif()
endfunction()

# --- CyDSP: audio blocks and buffers, lock-free SPSC queues, numerical kernels ---------------------
function(cyrtc_resolve_cydsp)
    if(TARGET CyDSP::CyDSP)
        message(STATUS "CyRTC dependency: CyDSP (existing target)")
        return()
    endif()
    _cyrtc_locate_checkout(_dir CyDSP)
    if(_dir)
        set(CYDSP_BUILD_TESTS OFF)
        set(CYDSP_BUILD_MEASUREMENTS OFF)
        set(CYDSP_COMPILE_CHECKS OFF)
        add_subdirectory("${_dir}" "${CMAKE_BINARY_DIR}/_deps/cydsp")
        message(STATUS "CyRTC dependency: CyDSP (source: ${_dir})")
    else()
        find_package(CyDSP CONFIG REQUIRED)
        message(STATUS "CyRTC dependency: CyDSP ${CyDSP_VERSION} (package: ${CyDSP_DIR})")
    endif()
endfunction()

# --- CyAudioCore: only its Core and Devices modules (microphone capture, loudspeaker playback) -----
function(cyrtc_resolve_cyaudiocore)
    if(TARGET CyAudioCore::Devices)
        message(STATUS "CyRTC dependency: CyAudioCore (existing target)")
        return()
    endif()
    if(TARGET CyAudioCore::Core)
        message(FATAL_ERROR
            "CyAudioCore was added without its Devices module (CYAUDIOCORE_BUILD_DEVICES=ON is required)")
    endif()
    _cyrtc_locate_checkout(_dir CyAudioCore)
    if(_dir)
        # Modular use: Files, Sources and Plugins are not needed and are left out of the build.
        set(CYAUDIOCORE_BUILD_DEVICES ON)
        set(CYAUDIOCORE_BUILD_FILES OFF)
        set(CYAUDIOCORE_BUILD_SOURCES OFF)
        set(CYAUDIOCORE_BUILD_PLUGINS OFF)
        set(CYAUDIOCORE_BUILD_TESTS OFF)
        set(CYAUDIOCORE_COMPILE_CHECKS OFF)
        add_subdirectory("${_dir}" "${CMAKE_BINARY_DIR}/_deps/cyaudiocore")
        message(STATUS "CyRTC dependency: CyAudioCore (source: ${_dir}, modules: Core Devices)")
    else()
        find_package(CyAudioCore 0.2 CONFIG REQUIRED COMPONENTS Core Devices)
        message(STATUS "CyRTC dependency: CyAudioCore ${CyAudioCore_VERSION} (package: ${CyAudioCore_DIR})")
    endif()
endfunction()
