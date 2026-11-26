#!/usr/bin/env bash
# Native Linux validation. Supply ecosystem checkouts beside CyRTC or installed packages.
set -euo pipefail
source_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-$source_dir/build/linux-native}"
mkdir -p "$build_dir"
build_dir="$(cd -- "$build_dir" && pwd)"

options=(
    -S "$source_dir" -B "$build_dir" -G Ninja
    "-DCMAKE_CXX_COMPILER=${CXX:-c++}"
    -DCMAKE_BUILD_TYPE=Release -DCYRTC_BUILD_TESTS=ON -DCYRTC_BUILD_EXAMPLES=ON
    -DCYRTC_WARNINGS_AS_ERRORS=ON
    -DCYRTC_WITH_OPUS=ON -DCYRTC_WITH_SPEEXDSP=ON
    -DCYRTC_WITH_OPENH264=ON -DCYRTC_WITH_LIBYUV=ON -DCYRTC_WITH_PIPEWIRE=ON
)
if [[ "${CYRTC_SANITIZERS:-0}" == 1 ]]; then
    options+=( -DCMAKE_BUILD_TYPE=Debug
        "-DCMAKE_CXX_FLAGS=${CXXFLAGS:-} -fsanitize=address,undefined -fno-omit-frame-pointer"
        "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined" )
    export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}"
    export UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}"
fi
cmake "${options[@]}" 2>&1 | tee "$build_dir/configure.log"
cmake --build "$build_dir" -j "${CYRTC_JOBS:-4}" 2>&1 | tee "$build_dir/build.log"
ctest --test-dir "$build_dir" --output-on-failure --output-junit "$build_dir/test-results.xml" \
    2>&1 | tee "$build_dir/tests.log"
"$build_dir/bin/cyrtc_loopback_audio" 2>&1 | tee "$build_dir/example.log"
