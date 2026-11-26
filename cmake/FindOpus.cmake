# FindOpus: locates libopus (BSD-3-Clause) and defines the imported target Opus::opus.
#
# Tried in order: the CMake package shipped by Opus 1.3+ and by vcpkg/Conan, pkg-config, then a
# plain search for opus/opus.h and the library.

if(TARGET Opus::opus)
    set(Opus_FOUND TRUE)
    return()
endif()

find_package(Opus CONFIG QUIET)
if(TARGET Opus::opus)
    set(Opus_FOUND TRUE)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_OPUS QUIET opus)
endif()

find_path(Opus_INCLUDE_DIR
    NAMES opus/opus.h
    HINTS ${PC_OPUS_INCLUDE_DIRS} ${PC_OPUS_INCLUDEDIR}
    PATH_SUFFIXES include)
find_library(Opus_LIBRARY
    NAMES opus libopus
    HINTS ${PC_OPUS_LIBRARY_DIRS} ${PC_OPUS_LIBDIR}
    PATH_SUFFIXES lib)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Opus
    REQUIRED_VARS Opus_LIBRARY Opus_INCLUDE_DIR
    VERSION_VAR PC_OPUS_VERSION)

if(Opus_FOUND AND NOT TARGET Opus::opus)
    add_library(Opus::opus UNKNOWN IMPORTED)
    # <opus/opus.h> and <opus.h> are both in use; CyRTC includes <opus.h>, as the CMake package does.
    set_target_properties(Opus::opus PROPERTIES
        IMPORTED_LOCATION "${Opus_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${Opus_INCLUDE_DIR};${Opus_INCLUDE_DIR}/opus")
    if(UNIX AND NOT APPLE)
        set_property(TARGET Opus::opus APPEND PROPERTY INTERFACE_LINK_LIBRARIES m)
    endif()
endif()
mark_as_advanced(Opus_INCLUDE_DIR Opus_LIBRARY)
