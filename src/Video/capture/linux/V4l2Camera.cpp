/// @file V4l2Camera.cpp
/// Webcam capture with V4L2: memory-mapped streaming I/O on a /dev/videoN node.
///
/// Deliberate limits of this backend:
/// - Only single-planar capture nodes (V4L2_CAP_VIDEO_CAPTURE) are used. Nodes that only speak the
///   multi-planar API (V4L2_CAP_VIDEO_CAPTURE_MPLANE, found on some SoC camera pipelines) are neither
///   listed nor opened.
/// - Only uncompressed formats are captured: YUYV, NV12, YU12, UYVY, NV21. CyRTC has no JPEG decoder,
///   so a camera that only offers MJPEG (or H.264) is listed but start() returns NotSupported.
/// - The frames handed to onFrame point straight into the driver's mmap'd buffer, which goes back to
///   the driver as soon as the callback returns.

#include "V4l2Camera.hpp"

#include "UniqueFd.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <linux/videodev2.h>

namespace cyrtc::detail {

namespace {

// ---------------------------------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------------------------------

constexpr std::uint32_t kCaptureType = V4L2_BUF_TYPE_VIDEO_CAPTURE;

/// Buffers asked from the driver. One is held by the capture thread while onFrame runs; the others
/// let the device keep capturing meanwhile.
constexpr std::uint32_t kBufferCount = 4;

/// Size requested when the caller leaves the choice to the source.
constexpr std::uint32_t kDefaultWidth = 1280;
constexpr std::uint32_t kDefaultHeight = 720;

/// Largest frame dimension accepted from a driver. It keeps every stride and size computation
/// below comfortably inside `int` and `std::size_t`, on 32-bit targets too.
constexpr std::uint32_t kMaxDimension = 16384;

/// Upper bound of the VIDIOC_ENUM_* loops, against a driver that never ends its enumeration.
constexpr std::uint32_t kMaxEnumeration = 256;

/// A V4L2 pixel format this backend can deliver, and the CyRTC layout it maps to.
struct FormatMapping {
    std::uint32_t fourcc;
    PixelFormat format;
};

/// In order of preference. YUYV comes first because it is what nearly every UVC webcam offers
/// uncompressed; the others are equivalent in quality and ordered by how common they are.
constexpr std::array<FormatMapping, 5> kFormats{{
    {V4L2_PIX_FMT_YUYV, PixelFormat::YUY2},
    {V4L2_PIX_FMT_NV12, PixelFormat::NV12},
    {V4L2_PIX_FMT_YUV420, PixelFormat::I420},
    {V4L2_PIX_FMT_UYVY, PixelFormat::UYVY},
    {V4L2_PIX_FMT_NV21, PixelFormat::NV21},
}};

// ---------------------------------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------------------------------

/// Type of the request parameter of ioctl(): `unsigned long` in glibc (and uClibc, which also
/// defines __GLIBC__), `int` in musl and bionic. The VIDIOC_* codes have their top bit set, so the
/// conversion has to be spelled out to stay warning-free on the latter.
#if defined(__GLIBC__)
using IoctlRequest = unsigned long;
#else
using IoctlRequest = int;
#endif

/// ioctl() that restarts when a signal interrupts it.
int xioctl(int fd, unsigned long request, void *argument) noexcept {
    int result = 0;
    do {
        result = ::ioctl(fd, static_cast<IoctlRequest>(request), argument);
    } while (result == -1 && errno == EINTR);
    return result;
}

/// Zeroes a V4L2 argument structure. The kernel expects the reserved fields to be zero, and
/// `T value{}` does not guarantee it here: these structures contain unions, of which
/// value-initialization only has to clear the first member.
template <class T>
void zero(T &value) noexcept {
    std::memset(&value, 0, sizeof(value));
}

[[nodiscard]] const FormatMapping *findMapping(std::uint32_t fourcc) noexcept {
    for (const FormatMapping &mapping : kFormats) {
        if (mapping.fourcc == fourcc) {
            return &mapping;
        }
    }
    return nullptr;
}

/// One buffer of the driver, mapped into this process. Unmapped on destruction. Movable so that it
/// can live in a std::vector, not assignable: nothing needs it.
class MappedBuffer {
public:
    MappedBuffer(void *address, std::size_t length) noexcept : address_(address), length_(length) {}

    MappedBuffer(MappedBuffer &&other) noexcept
        : address_(std::exchange(other.address_, nullptr)), length_(std::exchange(other.length_, 0)) {}

    MappedBuffer(const MappedBuffer &) = delete;
    MappedBuffer &operator=(const MappedBuffer &) = delete;
    MappedBuffer &operator=(MappedBuffer &&) = delete;

    ~MappedBuffer() {
        if (address_ != nullptr) {
            ::munmap(address_, length_);
        }
    }

    [[nodiscard]] const std::uint8_t *data() const noexcept {
        return static_cast<const std::uint8_t *>(address_);
    }

private:
    // nullptr marks a moved-from object: mmap() never returns it without MAP_FIXED.
    void *address_{nullptr};
    std::size_t length_{0};
};

// ---------------------------------------------------------------------------------------------------
// Device discovery
// ---------------------------------------------------------------------------------------------------

/// Opens `path` and checks that it is a node this backend can capture from: a character device
/// whose own capabilities include single-planar video capture and streaming I/O. Returns an empty
/// descriptor otherwise. `card`, when given, receives the name reported by the driver.
[[nodiscard]] UniqueFd openCaptureDevice(const char *path, std::string *card) {
    int raw = -1;
    do {
        // Non-blocking, so that VIDIOC_DQBUF never parks the capture thread where stop() cannot
        // wake it: the thread waits in poll() instead.
        raw = ::open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    } while (raw < 0 && errno == EINTR);
    UniqueFd fd(raw);
    if (!fd.valid()) {
        return {};
    }

    struct stat status;
    if (::fstat(fd.get(), &status) != 0 || !S_ISCHR(status.st_mode)) {
        return {};
    }

    v4l2_capability capability;
    zero(capability);
    if (xioctl(fd.get(), VIDIOC_QUERYCAP, &capability) < 0) {
        return {};
    }
    // `capabilities` describes the whole physical device; `device_caps` this node only. A UVC
    // webcam typically exposes a second node that carries metadata and cannot capture video.
    const std::uint32_t caps = (capability.capabilities & V4L2_CAP_DEVICE_CAPS) != 0
                                   ? capability.device_caps
                                   : capability.capabilities;
    if ((caps & V4L2_CAP_VIDEO_CAPTURE) == 0 || (caps & V4L2_CAP_STREAMING) == 0) {
        return {};
    }

    if (card != nullptr) {
        const char *text = reinterpret_cast<const char *>(capability.card);
        const char *end = std::find(text, text + sizeof(capability.card), '\0');
        card->assign(text, end);
    }
    return fd;
}

/// Parses "videoN" and yields N. Rejects every other name of /dev.
[[nodiscard]] bool parseVideoNodeIndex(std::string_view name, unsigned long &index) noexcept {
    constexpr std::string_view prefix = "video";
    constexpr std::size_t maxDigits = 6;
    if (name.size() <= prefix.size() || name.size() > prefix.size() + maxDigits ||
        name.substr(0, prefix.size()) != prefix) {
        return false;
    }
    unsigned long value = 0;
    for (const char character : name.substr(prefix.size())) {
        if (character < '0' || character > '9') {
            return false;
        }
        value = value * 10 + static_cast<unsigned long>(character - '0');
    }
    index = value;
    return true;
}

struct DirectoryCloser {
    void operator()(DIR *directory) const noexcept { ::closedir(directory); }
};

/// Paths of the /dev/videoN nodes, sorted by N so that the enumeration order is stable.
[[nodiscard]] std::vector<std::string> listVideoNodes() {
    std::vector<std::pair<unsigned long, std::string>> nodes;
    const std::unique_ptr<DIR, DirectoryCloser> directory(::opendir("/dev"));
    if (!directory) {
        return {};
    }
    while (const dirent *entry = ::readdir(directory.get())) {
        unsigned long index = 0;
        if (parseVideoNodeIndex(entry->d_name, index)) {
            nodes.emplace_back(index, std::string("/dev/") + entry->d_name);
        }
    }
    std::sort(nodes.begin(), nodes.end());

    std::vector<std::string> paths;
    paths.reserve(nodes.size());
    for (auto &node : nodes) {
        paths.push_back(std::move(node.second));
    }
    return paths;
}

// ---------------------------------------------------------------------------------------------------
// Format negotiation
// ---------------------------------------------------------------------------------------------------

/// Picks the pixel format to capture in: the caller's preferred one when the device offers it,
/// otherwise the first of kFormats the device offers. nullptr when the device offers none of them,
/// which in practice means a camera that only produces MJPEG or H.264.
[[nodiscard]] const FormatMapping *chooseFormat(int fd, PixelFormat preferred) noexcept {
    std::array<bool, kFormats.size()> offered{};
    for (std::uint32_t index = 0; index < kMaxEnumeration; ++index) {
        v4l2_fmtdesc description;
        zero(description);
        description.index = index;
        description.type = kCaptureType;
        if (xioctl(fd, VIDIOC_ENUM_FMT, &description) < 0) {
            break; // EINVAL ends the enumeration
        }
        for (std::size_t i = 0; i < kFormats.size(); ++i) {
            if (kFormats[i].fourcc == description.pixelformat) {
                offered[i] = true;
            }
        }
    }

    for (std::size_t i = 0; i < kFormats.size(); ++i) {
        if (offered[i] && kFormats[i].format == preferred) {
            return &kFormats[i];
        }
    }
    for (std::size_t i = 0; i < kFormats.size(); ++i) {
        if (offered[i]) {
            return &kFormats[i];
        }
    }
    return nullptr;
}

struct FrameSize {
    std::uint32_t width{0};
    std::uint32_t height{0};
};

[[nodiscard]] std::uint64_t absDifference(std::uint32_t a, std::uint32_t b) noexcept {
    return a > b ? a - b : b - a;
}

/// `wanted` clamped to [minimum, maximum], then rounded down onto the grid `minimum + k * step`.
[[nodiscard]] std::uint32_t snapToRange(std::uint32_t wanted, std::uint32_t minimum, std::uint32_t maximum,
                                        std::uint32_t step) noexcept {
    if (maximum < minimum) {
        return wanted; // nonsense from the driver: let VIDIOC_S_FMT sort it out
    }
    const std::uint32_t clamped = std::clamp(wanted, minimum, maximum);
    return step > 1 ? minimum + ((clamped - minimum) / step) * step : clamped;
}

/// The frame size the device supports for `fourcc` that is closest to `wanted`. When the driver
/// does not implement the enumeration, `wanted` is returned as is: VIDIOC_S_FMT adjusts it anyway.
[[nodiscard]] FrameSize chooseFrameSize(int fd, std::uint32_t fourcc, FrameSize wanted) noexcept {
    FrameSize best = wanted;
    std::uint64_t bestDistance = std::numeric_limits<std::uint64_t>::max();
    for (std::uint32_t index = 0; index < kMaxEnumeration; ++index) {
        v4l2_frmsizeenum entry;
        zero(entry);
        entry.index = index;
        entry.pixel_format = fourcc;
        if (xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &entry) < 0) {
            break;
        }
        if (entry.type != V4L2_FRMSIZE_TYPE_DISCRETE) {
            // Stepwise or continuous: one single entry describes the whole range.
            const v4l2_frmsize_stepwise &range = entry.stepwise;
            return {snapToRange(wanted.width, range.min_width, range.max_width, range.step_width),
                    snapToRange(wanted.height, range.min_height, range.max_height, range.step_height)};
        }
        const std::uint64_t candidate = absDifference(entry.discrete.width, wanted.width) +
                                        absDifference(entry.discrete.height, wanted.height);
        if (candidate < bestDistance) {
            bestDistance = candidate;
            best = {entry.discrete.width, entry.discrete.height};
        }
    }
    return best;
}

/// Asks the driver for `framesPerSecond`. Best effort: a driver that cannot change its rate, or
/// that picks another one, is not an error, the pipeline copes with whatever rate frames arrive at.
void applyFrameRate(int fd, float framesPerSecond) noexcept {
    const double fps = static_cast<double>(framesPerSecond);
    if (!(fps >= 1.0) || fps > 1000.0) { // also rejects NaN
        return;
    }
    v4l2_streamparm current;
    zero(current);
    current.type = kCaptureType;
    if (xioctl(fd, VIDIOC_G_PARM, &current) < 0 ||
        (current.parm.capture.capability & V4L2_CAP_TIMEPERFRAME) == 0) {
        return;
    }

    v4l2_streamparm wanted;
    zero(wanted);
    wanted.type = kCaptureType;
    // V4L2 takes the frame interval, the inverse of the rate. Thousandths keep rates such as
    // 29.97 representable; the driver rounds to the nearest interval it supports.
    wanted.parm.capture.timeperframe.numerator = 1000;
    wanted.parm.capture.timeperframe.denominator = static_cast<std::uint32_t>(std::lround(fps * 1000.0));
    (void)xioctl(fd, VIDIOC_S_PARM, &wanted);
}

/// Where the planes of a frame are inside one driver buffer.
struct FrameLayout {
    PixelFormat format{PixelFormat::Unknown};
    int width{0};
    int height{0};
    std::array<std::size_t, 3> offsets{};
    std::array<int, 3> strides{};
    /// Bytes a buffer must hold for every plane to be readable.
    std::size_t requiredBytes{0};
};

/// Derives the plane layout from what VIDIOC_S_FMT granted. False when the driver's answer cannot
/// be expressed as a valid VideoFrameView.
[[nodiscard]] bool computeLayout(PixelFormat format, const v4l2_pix_format &pix,
                                 FrameLayout &layout) noexcept {
    if (pix.width == 0 || pix.height == 0 || pix.width > kMaxDimension || pix.height > kMaxDimension ||
        pix.bytesperline > kMaxDimension * 4) {
        return false;
    }
    const int width = static_cast<int>(pix.width);
    const int height = static_cast<int>(pix.height);
    const int planes = planeCount(format);
    const int lumaRowBytes = planeRowBytes(format, 0, width);
    // Some drivers leave bytesperline at 0, meaning "no padding".
    const int lumaStride = std::max(static_cast<int>(pix.bytesperline), lumaRowBytes);

    layout = FrameLayout{};
    layout.format = format;
    layout.width = width;
    layout.height = height;
    layout.strides[0] = lumaStride;
    std::size_t end = static_cast<std::size_t>(lumaStride) * static_cast<std::size_t>(height - 1) +
                      static_cast<std::size_t>(lumaRowBytes);

    if (planes > 1) {
        // Single-buffer planar formats: bytesperline describes the first plane, the other planes
        // follow it without a gap and their stride is scaled like their width. That is half the
        // luma stride for the U and V planes of YU12, and the luma stride for the interleaved
        // chroma plane of NV12 and NV21.
        const int chromaStride = format == PixelFormat::I420 ? lumaStride / 2 : lumaStride;
        const int chromaRows = planeRows(format, 1, height);
        std::size_t offset = static_cast<std::size_t>(lumaStride) * static_cast<std::size_t>(height);
        for (int plane = 1; plane < planes; ++plane) {
            const int rowBytes = planeRowBytes(format, plane, width);
            if (chromaStride < rowBytes) {
                return false; // odd width with an unpadded stride
            }
            const auto slot = static_cast<std::size_t>(plane);
            layout.strides[slot] = chromaStride;
            layout.offsets[slot] = offset;
            end = offset + static_cast<std::size_t>(chromaStride) * static_cast<std::size_t>(chromaRows - 1) +
                  static_cast<std::size_t>(rowBytes);
            offset += static_cast<std::size_t>(chromaStride) * static_cast<std::size_t>(chromaRows);
        }
    }
    layout.requiredBytes = end;
    return true;
}

// ---------------------------------------------------------------------------------------------------
// The source
// ---------------------------------------------------------------------------------------------------

/// Everything one capture run owns. Members are destroyed in reverse order: the buffers are unmapped
/// before the device is closed. Closing the device also stops the stream, which is what unwinds a
/// start() that fails half-way.
struct Session {
    UniqueFd device;
    /// eventfd written by stop() to get the capture thread out of poll().
    UniqueFd wake;
    std::vector<MappedBuffer> buffers;
    FrameLayout layout;
    bool streaming{false};
};

class V4l2Camera final : public IVideoCaptureSource {
public:
    V4l2Camera(std::string path, std::string name) noexcept
        : path_(std::move(path)), name_(std::move(name)) {}
    ~V4l2Camera() override { teardown(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return CaptureKind::Camera; }

    [[nodiscard]] std::string name() const override {
        try {
            return name_.empty() ? path_ : name_;
        } catch (...) {
            return {};
        }
    }

    Status start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) override;
    void stop() override { teardown(); }
    [[nodiscard]] bool isRunning() const noexcept override { return running_.load(); }

private:
    [[nodiscard]] Status openSession(const VideoCaptureFormat &wanted, Session &session) const;
    void captureLoop() noexcept;
    void deliver(const v4l2_buffer &buffer, TimePoint captureTime) noexcept;
    bool teardown() noexcept;

    const std::string path_;
    const std::string name_;

    /// True from a successful start() until stop(), or until the capture fails by itself.
    std::atomic<bool> running_{false};

    // Written by start() and teardown() only while no capture thread exists, read by the capture
    // thread: the thread's creation and its join are the synchronization points.
    Session session_;
    VideoCaptureCallbacks callbacks_;
    std::thread thread_;
};

Status V4l2Camera::start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) {
    if (!callbacks.onFrame) {
        return RtcError::InvalidArgument;
    }
    if (running_.load()) {
        return RtcError::InvalidState;
    }
    // A capture that ended by itself (camera unplugged) still owns its thread and its buffers.
    if (!teardown()) {
        return RtcError::InvalidState;
    }

    RtcError failure = RtcError::CaptureFailure;
    try {
        Session session;
        if (const Status opened = openSession(format, session); !opened) {
            return opened; // `session` closes whatever was opened
        }
        session_ = std::move(session);
        callbacks_ = std::move(callbacks);
        running_.store(true);
        thread_ = std::thread([this] { captureLoop(); });
        return {};
    } catch (const std::bad_alloc &) {
        failure = RtcError::OutOfMemory;
    } catch (...) {
        // std::system_error from std::thread: reported as CaptureFailure
    }
    teardown();
    return failure;
}

Status V4l2Camera::openSession(const VideoCaptureFormat &wanted, Session &session) const {
    session.device = openCaptureDevice(path_.c_str(), nullptr);
    if (!session.device.valid()) {
        return RtcError::CaptureFailure;
    }
    const int fd = session.device.get();

    // No JPEG decoder in this library: a camera that offers nothing but MJPEG (many do above 720p)
    // or H.264 cannot be used.
    const FormatMapping *choice = chooseFormat(fd, wanted.preferredFormat);
    if (choice == nullptr) {
        return RtcError::NotSupported;
    }

    FrameSize size{kDefaultWidth, kDefaultHeight};
    if (wanted.width > 0 && wanted.height > 0) {
        size.width = std::min(static_cast<std::uint32_t>(wanted.width), kMaxDimension);
        size.height = std::min(static_cast<std::uint32_t>(wanted.height), kMaxDimension);
    }
    size = chooseFrameSize(fd, choice->fourcc, size);

    v4l2_format format;
    zero(format);
    format.type = kCaptureType;
    format.fmt.pix.width = size.width;
    format.fmt.pix.height = size.height;
    format.fmt.pix.pixelformat = choice->fourcc;
    format.fmt.pix.field = V4L2_FIELD_ANY;
    if (xioctl(fd, VIDIOC_S_FMT, &format) < 0) {
        return RtcError::CaptureFailure; // typically EBUSY: another process is streaming
    }
    // VIDIOC_S_FMT succeeds with whatever the driver could do: the size, the line padding and even
    // the pixel format it returns are the truth, not what was asked.
    const FormatMapping *granted = findMapping(format.fmt.pix.pixelformat);
    if (granted == nullptr || !computeLayout(granted->format, format.fmt.pix, session.layout)) {
        return RtcError::NotSupported;
    }

    // After the format, because setting it may reset the frame interval, and before the buffers
    // exist, because some drivers refuse to change the rate once buffers are allocated.
    applyFrameRate(fd, wanted.framesPerSecond);

    v4l2_requestbuffers allocation;
    zero(allocation);
    allocation.count = kBufferCount;
    allocation.type = kCaptureType;
    allocation.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &allocation) < 0 || allocation.count < 2) {
        return RtcError::CaptureFailure;
    }

    // Reserved up front so that emplace_back() below cannot throw and leak a fresh mapping.
    session.buffers.reserve(allocation.count);
    for (std::uint32_t index = 0; index < allocation.count; ++index) {
        v4l2_buffer buffer;
        zero(buffer);
        buffer.type = kCaptureType;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = index;
        if (xioctl(fd, VIDIOC_QUERYBUF, &buffer) < 0 || buffer.length < session.layout.requiredBytes) {
            return RtcError::CaptureFailure;
        }
        void *address = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                               static_cast<off_t>(buffer.m.offset));
        if (address == MAP_FAILED) {
            return RtcError::CaptureFailure;
        }
        session.buffers.emplace_back(address, buffer.length);
    }

    session.wake = UniqueFd(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    if (!session.wake.valid()) {
        return RtcError::CaptureFailure;
    }

    for (std::uint32_t index = 0; index < allocation.count; ++index) {
        v4l2_buffer buffer;
        zero(buffer);
        buffer.type = kCaptureType;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = index;
        if (xioctl(fd, VIDIOC_QBUF, &buffer) < 0) {
            return RtcError::CaptureFailure;
        }
    }

    int type = static_cast<int>(kCaptureType);
    if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) {
        return RtcError::CaptureFailure; // e.g. ENOSPC: not enough USB bandwidth for this mode
    }
    session.streaming = true;
    return {};
}

void V4l2Camera::captureLoop() noexcept {
    const int device = session_.device.get();
    bool failed = false;

    for (;;) {
        std::array<pollfd, 2> fds{};
        fds[0].fd = device;
        fds[0].events = POLLIN;
        fds[1].fd = session_.wake.get();
        fds[1].events = POLLIN;

        const int ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), -1);
        if (ready < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            failed = true;
            break;
        }
        if (fds[1].revents != 0) {
            break; // stop() asked; checked first so that a busy device cannot delay it
        }
        // The kernel raises POLLERR when the queue is in error or no longer streaming, which is
        // what happens when the camera is unplugged.
        if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            failed = true;
            break;
        }
        if ((fds[0].revents & POLLIN) == 0) {
            continue;
        }

        v4l2_buffer buffer;
        zero(buffer);
        buffer.type = kCaptureType;
        buffer.memory = V4L2_MEMORY_MMAP;
        if (xioctl(device, VIDIOC_DQBUF, &buffer) < 0) {
            if (errno == EAGAIN) {
                continue; // spurious wake-up: no buffer is ready after all
            }
            // ENODEV (device gone), EIO and the rest are final. A frame that was merely corrupted
            // in transit is dequeued successfully with V4L2_BUF_FLAG_ERROR instead.
            failed = true;
            break;
        }
        const TimePoint captureTime = Clock::now();

        deliver(buffer, captureTime);

        if (xioctl(device, VIDIOC_QBUF, &buffer) < 0) {
            failed = true;
            break;
        }
    }

    if (failed) {
        // Cleared first, so that an application that looks at isRunning() from onError sees the
        // source stopped. The device itself is released by the next stop() or start().
        running_.store(false);
        if (callbacks_.onError) {
            try {
                callbacks_.onError(RtcError::CaptureFailure);
            } catch (...) {
                // an exception must not leave the capture thread
            }
        }
    }
}

void V4l2Camera::deliver(const v4l2_buffer &buffer, TimePoint captureTime) noexcept {
    const FrameLayout &layout = session_.layout;
    // Dropped: frames the driver flags as damaged, and truncated ones, whose tail would show
    // whatever the previous frame left in the buffer.
    if ((buffer.flags & V4L2_BUF_FLAG_ERROR) != 0 || buffer.index >= session_.buffers.size() ||
        buffer.bytesused < layout.requiredBytes) {
        return;
    }
    const std::uint8_t *base = session_.buffers[buffer.index].data();

    VideoFrameView view;
    view.format = layout.format;
    view.width = layout.width;
    view.height = layout.height;
    for (int plane = 0; plane < planeCount(layout.format); ++plane) {
        const auto slot = static_cast<std::size_t>(plane);
        view.planes[slot].data = base + layout.offsets[slot];
        view.planes[slot].stride = layout.strides[slot];
    }
    view.captureTime = captureTime;

    try {
        callbacks_.onFrame(view);
    } catch (...) {
        // an exception must not leave the capture thread
    }
}

bool V4l2Camera::teardown() noexcept {
    if (thread_.get_id() == std::this_thread::get_id()) {
        // stop() called from a callback, which the interface forbids: the capture thread cannot
        // join itself.
        return false;
    }
    if (thread_.joinable()) {
        const std::uint64_t one = 1;
        ssize_t written = 0;
        do {
            written = ::write(session_.wake.get(), &one, sizeof(one));
        } while (written < 0 && errno == EINTR);
        thread_.join();
    }
    running_.store(false);

    if (session_.streaming && session_.device.valid()) {
        int type = static_cast<int>(kCaptureType);
        (void)xioctl(session_.device.get(), VIDIOC_STREAMOFF, &type);
    }
    session_ = Session{};
    // Releases whatever the callbacks captured, now that none of them can run any more.
    callbacks_ = VideoCaptureCallbacks{};
    return true;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------

std::vector<CaptureDeviceInfo> enumerateV4l2Cameras() noexcept {
    try {
        std::vector<CaptureDeviceInfo> cameras;
        for (const std::string &path : listVideoNodes()) {
            std::string card;
            if (!openCaptureDevice(path.c_str(), &card).valid()) {
                continue;
            }
            CaptureDeviceInfo info;
            info.id = path;
            info.name = card.empty() ? path : card;
            info.kind = CaptureKind::Camera;
            info.isDefault = cameras.empty();
            // width and height stay 0: the mode is only chosen by start().
            cameras.push_back(std::move(info));
        }
        return cameras;
    } catch (...) {
        return {};
    }
}

Result<std::shared_ptr<IVideoCaptureSource>> createV4l2Camera(const CameraCaptureOptions &options) noexcept {
    try {
        std::string path = options.id;
        std::string name;
        if (path.empty()) {
            std::vector<CaptureDeviceInfo> cameras = enumerateV4l2Cameras();
            if (cameras.empty()) {
                return RtcError::InvalidArgument;
            }
            path = std::move(cameras.front().id);
            name = std::move(cameras.front().name);
        } else if (!openCaptureDevice(path.c_str(), &name).valid()) {
            return RtcError::InvalidArgument;
        }
        // The device is closed again here and reopened by start(): an idle source holds no
        // descriptor and does not keep the camera powered.
        std::shared_ptr<IVideoCaptureSource> source =
            std::make_shared<V4l2Camera>(std::move(path), std::move(name));
        return source;
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    } catch (...) {
        return RtcError::InternalError;
    }
}

} // namespace cyrtc::detail
