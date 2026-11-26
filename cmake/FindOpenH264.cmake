# FindOpenH264: locates OpenH264 (BSD-2-Clause) and defines the imported target OpenH264::OpenH264.
# Hint: CYRTC_OPENH264_ROOT, a prefix that holds include/wels/codec_api.h and the library.
#
# OpenH264 builds with make or meson and installs a pkg-config file. The binaries Cisco publishes
# (https://github.com/cisco/openh264/releases) come with Cisco's coverage of the H.264 patent
# royalties; building the library yourself does not. Linking the import library of the Cisco DLL, or
# the shared object, keeps that binary replaceable.

if(TARGET OpenH264::OpenH264)
    set(OpenH264_FOUND TRUE)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_OPENH264 QUIET openh264)
endif()

find_path(OpenH264_INCLUDE_DIR
    NAMES wels/codec_api.h
    HINTS ${CYRTC_OPENH264_ROOT} ${PC_OPENH264_INCLUDE_DIRS} ${PC_OPENH264_INCLUDEDIR}
    PATH_SUFFIXES include)
find_library(OpenH264_LIBRARY
    NAMES openh264 libopenh264 openh264_dll welsenc
    HINTS ${CYRTC_OPENH264_ROOT} ${PC_OPENH264_LIBRARY_DIRS} ${PC_OPENH264_LIBDIR}
    PATH_SUFFIXES lib)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(OpenH264
    REQUIRED_VARS OpenH264_LIBRARY OpenH264_INCLUDE_DIR
    VERSION_VAR PC_OPENH264_VERSION)

if(OpenH264_FOUND AND NOT TARGET OpenH264::OpenH264)
    add_library(OpenH264::OpenH264 UNKNOWN IMPORTED)
    set_target_properties(OpenH264::OpenH264 PROPERTIES
        IMPORTED_LOCATION "${OpenH264_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${OpenH264_INCLUDE_DIR}")
    if(UNIX AND NOT APPLE AND NOT ANDROID)
        find_package(Threads QUIET)
        if(TARGET Threads::Threads)
            set_property(TARGET OpenH264::OpenH264 APPEND PROPERTY INTERFACE_LINK_LIBRARIES Threads::Threads)
        endif()
    endif()
endif()
mark_as_advanced(OpenH264_INCLUDE_DIR OpenH264_LIBRARY)
