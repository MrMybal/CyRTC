# FindSpeexDSP: locates libspeexdsp (BSD-3-Clause) and defines the imported target
# SpeexDSP::SpeexDSP. Hint: CYRTC_SPEEXDSP_ROOT.

if(TARGET SpeexDSP::SpeexDSP)
    set(SpeexDSP_FOUND TRUE)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_SPEEXDSP QUIET speexdsp)
endif()

find_path(SpeexDSP_INCLUDE_DIR
    NAMES speex/speex_echo.h
    HINTS ${CYRTC_SPEEXDSP_ROOT} ${PC_SPEEXDSP_INCLUDE_DIRS} ${PC_SPEEXDSP_INCLUDEDIR}
    PATH_SUFFIXES include)
find_library(SpeexDSP_LIBRARY
    NAMES speexdsp libspeexdsp
    HINTS ${CYRTC_SPEEXDSP_ROOT} ${PC_SPEEXDSP_LIBRARY_DIRS} ${PC_SPEEXDSP_LIBDIR}
    PATH_SUFFIXES lib)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(SpeexDSP
    REQUIRED_VARS SpeexDSP_LIBRARY SpeexDSP_INCLUDE_DIR
    VERSION_VAR PC_SPEEXDSP_VERSION)

if(SpeexDSP_FOUND AND NOT TARGET SpeexDSP::SpeexDSP)
    add_library(SpeexDSP::SpeexDSP UNKNOWN IMPORTED)
    set_target_properties(SpeexDSP::SpeexDSP PROPERTIES
        IMPORTED_LOCATION "${SpeexDSP_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${SpeexDSP_INCLUDE_DIR}")
    if(UNIX AND NOT APPLE)
        set_property(TARGET SpeexDSP::SpeexDSP APPEND PROPERTY INTERFACE_LINK_LIBRARIES m)
    endif()
endif()
mark_as_advanced(SpeexDSP_INCLUDE_DIR SpeexDSP_LIBRARY)
