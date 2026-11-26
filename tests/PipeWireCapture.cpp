// Receives a synthetic PipeWire video node supplied by run_pipewire_capture.py. No portal,
// microphone, camera or physical screen is accessed by this test.
#include <CyRTC/Video/Capture.hpp>
#include <CyRTC/Video/ColorConverter.hpp>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char **argv) {
    using namespace cyrtc;
    if (argc != 3)
        return 2;
    std::uint32_t node = 0;
    const std::string_view number{argv[2]};
    const auto parsed = std::from_chars(number.data(), number.data() + number.size(), node);
    if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size() || node == 0)
        return 2;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (std::strlen(argv[1]) >= sizeof(address.sun_path))
        return 2;
    std::strcpy(address.sun_path, argv[1]);
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 1;
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) {
        ::close(fd);
        return 1;
    }
    ScreenCaptureOptions options;
    options.nativeFd = fd;
    options.nativeNodeId = node;
    auto source = createScreenCaptureSource(options);
    if (!source) {
        ::close(fd);
        return 1;
    }

    std::mutex mutex;
    std::condition_variable changed;
    int frames = 0, invalid = 0;
    bool failed = false;
    const auto mainThread = std::this_thread::get_id();
    ColorConverter converter;
    VideoFrameBuffer converted;
    VideoCaptureCallbacks callbacks;
    callbacks.onFrame = [&](const VideoFrameView &frame) {
        const bool valid = frame.isValid() && frame.format == PixelFormat::UYVY && frame.width == 320 &&
                           frame.height == 240 && std::this_thread::get_id() != mainThread &&
                           frame.captureTime != TimePoint{} &&
                           static_cast<bool>(converter.toI420(frame, converted, 64, 48));
        {
            const std::lock_guard lock(mutex);
            ++frames;
            if (!valid)
                ++invalid;
        }
        changed.notify_one();
    };
    callbacks.onError = [&](RtcError reason) {
        std::fprintf(stderr, "PipeWire capture error: %.*s\n", static_cast<int>(toString(reason).size()),
                     toString(reason).data());
        {
            const std::lock_guard lock(mutex);
            failed = true;
        }
        changed.notify_one();
    };
    if (!(*source)->start({320, 240, 25.0F, PixelFormat::UYVY}, std::move(callbacks)))
        return 1;
    std::puts("CAPTURE_READY");
    std::fflush(stdout);
    bool arrived = false;
    {
        std::unique_lock lock(mutex);
        arrived = changed.wait_for(lock, std::chrono::seconds{10}, [&] { return frames >= 10 || failed; });
    }
    (*source)->stop();
    int stoppedAt = 0;
    {
        const std::lock_guard lock(mutex);
        stoppedAt = frames;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{100});
    const std::lock_guard lock(mutex);
    std::printf("frames=%d invalid=%d stopped=%d running=%d\n", frames, invalid, stoppedAt,
                (*source)->isRunning() ? 1 : 0);
    return arrived && !failed && invalid == 0 && frames >= 10 && frames == stoppedAt &&
                   !(*source)->isRunning()
               ? 0
               : 1;
}
