# Warning levels for the targets built by this project. They are PRIVATE on purpose: a CyRTC target
# never imposes flags on the projects that consume it.
function(cyrtc_set_warnings target)
    if(MSVC)
        # Covers cl and clang-cl.
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(CYRTC_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wnon-virtual-dtor
            -Woverloaded-virtual)
        if(CYRTC_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# Common properties of the CyRTC static libraries.
function(cyrtc_configure_library target export_name)
    set_target_properties(${target} PROPERTIES
        EXPORT_NAME ${export_name}
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON)
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src")
    if(WIN32)
        # Keep <windows.h> from defining min/max and from pulling in winsock 1.
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    cyrtc_set_warnings(${target})
endfunction()
