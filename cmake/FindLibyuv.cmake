# FindLibyuv: locates libyuv (BSD-3-Clause) and defines the imported target Libyuv::Libyuv.
#
# libyuv has no official CMake package. vcpkg ships one (target "yuv"); distributions ship a bare
# header and library, sometimes with a pkg-config file.

if(TARGET Libyuv::Libyuv)
    set(Libyuv_FOUND TRUE)
    return()
endif()

find_package(libyuv CONFIG QUIET)
if(TARGET yuv)
    add_library(Libyuv::Libyuv INTERFACE IMPORTED)
    set_target_properties(Libyuv::Libyuv PROPERTIES INTERFACE_LINK_LIBRARIES yuv)
    set(Libyuv_FOUND TRUE)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_LIBYUV QUIET libyuv)
endif()

find_path(Libyuv_INCLUDE_DIR
    NAMES libyuv.h
    HINTS ${PC_LIBYUV_INCLUDE_DIRS} ${PC_LIBYUV_INCLUDEDIR}
    PATH_SUFFIXES include)
find_library(Libyuv_LIBRARY
    NAMES yuv libyuv
    HINTS ${PC_LIBYUV_LIBRARY_DIRS} ${PC_LIBYUV_LIBDIR}
    PATH_SUFFIXES lib)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Libyuv
    REQUIRED_VARS Libyuv_LIBRARY Libyuv_INCLUDE_DIR
    VERSION_VAR PC_LIBYUV_VERSION)

if(Libyuv_FOUND AND NOT TARGET Libyuv::Libyuv)
    add_library(Libyuv::Libyuv UNKNOWN IMPORTED)
    set_target_properties(Libyuv::Libyuv PROPERTIES
        IMPORTED_LOCATION "${Libyuv_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${Libyuv_INCLUDE_DIR}")
endif()
mark_as_advanced(Libyuv_INCLUDE_DIR Libyuv_LIBRARY)
