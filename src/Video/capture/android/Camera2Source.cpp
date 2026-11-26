/// @file Camera2Source.cpp
/// Camera capture with the Camera2 NDK: a repeating request renders into an AImageReader, whose
/// listener hands the YUV planes to the application without copying them when their layout allows.
///
/// Threads. Two NDK threads call into this file: the listener thread of the image reader (frames)
/// and the callback thread of the camera device (disconnection, errors). Both go through one mutex
/// (CameraRun), which is what makes the application's callbacks mutually exclusive and gives stop()
/// a point after which none runs.

#include "Camera2Source.hpp"

#include "NdkSupport.hpp"

#include <camera/NdkCameraCaptureSession.h>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraError.h>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraMetadata.h>
#include <camera/NdkCameraMetadataTags.h>
#include <camera/NdkCaptureRequest.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace cyrtc::detail {
namespace {

// ---------------------------------------------------------------------------------------------------
// Owning handles
// ---------------------------------------------------------------------------------------------------

struct ManagerDeleter {
    void operator()(ACameraManager *manager) const noexcept { ACameraManager_delete(manager); }
};
struct IdListDeleter {
    void operator()(ACameraIdList *list) const noexcept { ACameraManager_deleteCameraIdList(list); }
};
struct MetadataDeleter {
    void operator()(ACameraMetadata *metadata) const noexcept { ACameraMetadata_free(metadata); }
};
struct DeviceDeleter {
    void operator()(ACameraDevice *device) const noexcept { (void)ACameraDevice_close(device); }
};
struct SessionOutputDeleter {
    void operator()(ACaptureSessionOutput *output) const noexcept { ACaptureSessionOutput_free(output); }
};
struct OutputContainerDeleter {
    void operator()(ACaptureSessionOutputContainer *container) const noexcept {
        ACaptureSessionOutputContainer_free(container);
    }
};
struct OutputTargetDeleter {
    void operator()(ACameraOutputTarget *target) const noexcept { ACameraOutputTarget_free(target); }
};
struct RequestDeleter {
    void operator()(ACaptureRequest *request) const noexcept { ACaptureRequest_free(request); }
};
struct SessionDeleter {
    void operator()(ACameraCaptureSession *session) const noexcept {
        // Both fail harmlessly when the device is already disconnected.
        (void)ACameraCaptureSession_stopRepeating(session);
        ACameraCaptureSession_close(session);
    }
};

using ManagerPtr = std::unique_ptr<ACameraManager, ManagerDeleter>;
using IdListPtr = std::unique_ptr<ACameraIdList, IdListDeleter>;
using MetadataPtr = std::unique_ptr<ACameraMetadata, MetadataDeleter>;
using DevicePtr = std::unique_ptr<ACameraDevice, DeviceDeleter>;
using SessionOutputPtr = std::unique_ptr<ACaptureSessionOutput, SessionOutputDeleter>;
using OutputContainerPtr = std::unique_ptr<ACaptureSessionOutputContainer, OutputContainerDeleter>;
using OutputTargetPtr = std::unique_ptr<ACameraOutputTarget, OutputTargetDeleter>;
using RequestPtr = std::unique_ptr<ACaptureRequest, RequestDeleter>;
using SessionPtr = std::unique_ptr<ACameraCaptureSession, SessionDeleter>;

// ---------------------------------------------------------------------------------------------------
// Camera characteristics
// ---------------------------------------------------------------------------------------------------

constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 720;
constexpr float kDefaultFramesPerSecond = 30.0F;

/// acquireLatestImage needs two free slots to skip to the newest image while one is being read;
/// one more absorbs a frame queued by the camera in the meantime.
constexpr std::int32_t kMaxImages = 4;

struct FrameSize {
    int width{0};
    int height{0};
};

struct FpsRange {
    std::int32_t min{0};
    std::int32_t max{0};
};

/// What the source needs to know about one camera.
struct CameraTraits {
    int facing{-1}; ///< ACAMERA_LENS_FACING_*, or -1 when the camera does not say.
    VideoRotation rotation{VideoRotation::None};
    std::vector<FrameSize> yuvSizes; ///< Output sizes for AIMAGE_FORMAT_YUV_420_888.
    std::vector<FpsRange> fpsRanges;
};

struct CameraEntry {
    std::string id;
    CameraTraits traits;
};

[[nodiscard]] VideoRotation rotationFromDegrees(std::int32_t degrees) noexcept {
    switch (((degrees % 360) + 360) % 360) {
    case 90:
        return VideoRotation::Cw90;
    case 180:
        return VideoRotation::Cw180;
    case 270:
        return VideoRotation::Cw270;
    default:
        return VideoRotation::None;
    }
}

[[nodiscard]] bool readTraits(ACameraManager *manager, const char *id, CameraTraits &traits) {
    ACameraMetadata *raw = nullptr;
    if (ACameraManager_getCameraCharacteristics(manager, id, &raw) != ACAMERA_OK || raw == nullptr) {
        return false;
    }
    const MetadataPtr metadata(raw);
    ACameraMetadata_const_entry entry{};

    if (ACameraMetadata_getConstEntry(metadata.get(), ACAMERA_LENS_FACING, &entry) == ACAMERA_OK &&
        entry.count >= 1) {
        traits.facing = entry.data.u8[0];
    }

    // The sensor orientation is the clockwise rotation that shows the image upright on a device
    // held in its natural orientation: the definition of VideoRotation. Following the device as it
    // turns would take the display rotation, which only Java code can read.
    if (ACameraMetadata_getConstEntry(metadata.get(), ACAMERA_SENSOR_ORIENTATION, &entry) == ACAMERA_OK &&
        entry.count >= 1) {
        traits.rotation = rotationFromDegrees(entry.data.i32[0]);
    }

    // Entries of four values: format, width, height, direction.
    if (ACameraMetadata_getConstEntry(metadata.get(), ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                                      &entry) == ACAMERA_OK) {
        for (std::uint32_t i = 0; i + 3 < entry.count; i += 4) {
            const std::int32_t *config = entry.data.i32 + i;
            if (config[0] == AIMAGE_FORMAT_YUV_420_888 && config[1] > 0 && config[2] > 0 &&
                config[3] == ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT) {
                traits.yuvSizes.push_back(FrameSize{config[1], config[2]});
            }
        }
    }

    // Entries of two values: lowest and highest frame rate.
    if (ACameraMetadata_getConstEntry(metadata.get(), ACAMERA_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES,
                                      &entry) == ACAMERA_OK) {
        for (std::uint32_t i = 0; i + 1 < entry.count; i += 2) {
            const FpsRange range{entry.data.i32[i], entry.data.i32[i + 1]};
            if (range.min > 0 && range.max >= range.min) {
                traits.fpsRanges.push_back(range);
            }
        }
    }
    return true;
}

/// Lists the cameras that can deliver YUV frames. Depth-only and infrared cameras have no
/// YUV_420_888 output and are left out: nothing here could show their images.
[[nodiscard]] RtcError scanCameras(ACameraManager *manager, std::vector<CameraEntry> &cameras) {
    ACameraIdList *raw = nullptr;
    const camera_status_t status = ACameraManager_getCameraIdList(manager, &raw);
    if (status != ACAMERA_OK || raw == nullptr) {
        ndk::logFailure("ACameraManager_getCameraIdList", status);
        return RtcError::CaptureFailure;
    }
    const IdListPtr list(raw);
    for (int i = 0; i < list->numCameras; ++i) {
        const char *id = list->cameraIds[i];
        CameraEntry camera;
        if (id != nullptr && readTraits(manager, id, camera.traits) && !camera.traits.yuvSizes.empty()) {
            camera.id = id;
            cameras.push_back(std::move(camera));
        }
    }
    return RtcError::None;
}

/// Index of the camera an empty id selects: the first front-facing one, the first one otherwise.
/// @pre !cameras.empty()
[[nodiscard]] std::size_t defaultCamera(const std::vector<CameraEntry> &cameras) noexcept {
    for (std::size_t i = 0; i < cameras.size(); ++i) {
        if (cameras[i].traits.facing == ACAMERA_LENS_FACING_FRONT) {
            return i;
        }
    }
    return 0;
}

/// The id is part of the name because phones commonly have several cameras facing the same way.
[[nodiscard]] std::string cameraName(const CameraEntry &camera) {
    const char *facing = "Camera";
    switch (camera.traits.facing) {
    case ACAMERA_LENS_FACING_FRONT:
        facing = "Front camera";
        break;
    case ACAMERA_LENS_FACING_BACK:
        facing = "Back camera";
        break;
    case ACAMERA_LENS_FACING_EXTERNAL:
        facing = "External camera";
        break;
    default:
        break;
    }
    return std::string(facing) + " " + camera.id;
}

/// The largest size that fits in `maxWidth` x `maxHeight`, or nullptr.
[[nodiscard]] const FrameSize *largestSizeWithin(const std::vector<FrameSize> &sizes, int maxWidth,
                                                 int maxHeight) noexcept {
    const FrameSize *best = nullptr;
    for (const FrameSize &size : sizes) {
        if (size.width <= maxWidth && size.height <= maxHeight &&
            (best == nullptr ||
             std::int64_t{size.width} * size.height > std::int64_t{best->width} * best->height)) {
            best = &size;
        }
    }
    return best;
}

/// The size closest to the request, or nullptr when the camera has none.
[[nodiscard]] const FrameSize *closestSize(const std::vector<FrameSize> &sizes, int width,
                                           int height) noexcept {
    if (width <= 0 || height <= 0) {
        width = kDefaultWidth;
        height = kDefaultHeight;
    }
    // Sensors deliver landscape buffers whatever way the phone is held, and report the rotation
    // separately: a portrait request is matched against the sizes turned on their side.
    if (height > width) {
        std::swap(width, height);
    }
    const FrameSize *best = nullptr;
    std::int64_t bestDistance = 0;
    for (const FrameSize &size : sizes) {
        const std::int64_t distance =
            std::abs(std::int64_t{size.width} - width) + std::abs(std::int64_t{size.height} - height);
        if (best == nullptr || distance < bestDistance) {
            best = &size;
            bestDistance = distance;
        }
    }
    return best;
}

/// The auto-exposure frame rate range that best serves a call at `requested` frames per second:
/// the upper bound closest to the request, then the lower bound closest to half of it, which lets
/// the exposure lengthen in a dark room without the frame rate collapsing.
[[nodiscard]] const FpsRange *closestFpsRange(const std::vector<FpsRange> &ranges, float requested) noexcept {
    if (!(requested > 0.0F)) { // also catches NaN
        requested = kDefaultFramesPerSecond;
    }
    const FpsRange *best = nullptr;
    float bestUpperGap = 0.0F;
    float bestLowerGap = 0.0F;
    for (const FpsRange &range : ranges) {
        // A few camera HALs report these in thousandths of a frame per second, like the old Camera
        // API did. The chosen range goes back to the camera untouched; only the comparison scales.
        const float scale = range.max >= 1000 ? 0.001F : 1.0F;
        const float upperGap = std::fabs(static_cast<float>(range.max) * scale - requested);
        const float lowerGap = std::fabs(static_cast<float>(range.min) * scale - requested * 0.5F);
        if (best == nullptr || upperGap < bestUpperGap ||
            (!(upperGap > bestUpperGap) && lowerGap < bestLowerGap)) {
            best = &range;
            bestUpperGap = upperGap;
            bestLowerGap = lowerGap;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------------------------------
// Image planes
// ---------------------------------------------------------------------------------------------------

struct PlaneRef {
    const std::uint8_t *data{nullptr};
    std::int64_t length{0};
    int rowStride{0};
    int pixelStride{0};
};

[[nodiscard]] bool readPlane(const AImage *image, int index, PlaneRef &plane) noexcept {
    std::uint8_t *data = nullptr;
    int length = 0;
    std::int32_t rowStride = 0;
    std::int32_t pixelStride = 0;
    if (AImage_getPlaneData(image, index, &data, &length) != AMEDIA_OK ||
        AImage_getPlaneRowStride(image, index, &rowStride) != AMEDIA_OK ||
        AImage_getPlanePixelStride(image, index, &pixelStride) != AMEDIA_OK) {
        return false;
    }
    if (data == nullptr || length <= 0 || rowStride <= 0 || pixelStride <= 0) {
        return false;
    }
    plane = PlaneRef{data, length, rowStride, pixelStride};
    return true;
}

/// True when `rows` rows of `rowBytes` bytes, the first one `offset` bytes into the plane, lie
/// inside the plane. The last row of a plane is usually shorter than its stride, hence the formula.
[[nodiscard]] bool covers(const PlaneRef &plane, std::int64_t offset, int rows,
                          std::int64_t rowBytes) noexcept {
    return offset + std::int64_t{rows - 1} * plane.rowStride + rowBytes <= plane.length;
}

// ---------------------------------------------------------------------------------------------------
// CameraRun
// ---------------------------------------------------------------------------------------------------

/// Everything one start() shares with the NDK threads, kept apart from the source so that a
/// callback which arrives late finds either this object, still alive, or nothing (see
/// ContextRegistry).
///
/// The mutex serialises the two NDK threads and is the gate stop() closes. It is never held by the
/// source while it calls into the NDK: closing the device and deleting the reader both wait for
/// their callback thread, which may be waiting for this mutex.
class CameraRun {
public:
    CameraRun(VideoCaptureCallbacks callbacks, VideoRotation rotation) noexcept
        : callbacks_(std::move(callbacks)), rotation_(rotation) {}

    // --- Called by the source, on the thread of start() or stop() ---

    /// Starts delivering. Returns false when the device failed while the session was being set up:
    /// start() must then fail, because nobody was listening to that error.
    [[nodiscard]] bool activate() noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != State::Starting || failedEarly_) {
            return false;
        }
        state_ = State::Running;
        running_.store(true);
        return true;
    }

    /// Ends the deliveries: once this returns, no application callback is running and none will
    /// run. Images keep being taken out of the reader and discarded, so the camera never stalls on
    /// a full queue while its session is being closed.
    void halt() noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != State::Closed) {
            state_ = State::Halted;
        }
        running_.store(false);
    }

    /// Makes the listener leave the reader alone: once this returns the reader can be deleted.
    void close() noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        state_ = State::Closed;
        running_.store(false);
    }

    [[nodiscard]] bool isRunning() const noexcept { return running_.load(); }

    /// True once the NDK reported the session closed, after which its pointer must not be used.
    [[nodiscard]] bool sessionClosed() const noexcept { return sessionClosed_.load(); }

    // --- Called on NDK threads ---

    /// Listener of the image reader.
    void onImage(AImageReader *reader) {
        const std::lock_guard<std::mutex> lock(mutex_);
        // AImageReader_delete() holds the reader's lock while it waits for this thread, and
        // acquiring an image takes that lock: after close() the reader must not be touched.
        if (state_ == State::Closed) {
            return;
        }
        AImage *raw = nullptr;
        if (AImageReader_acquireLatestImage(reader, &raw) != AMEDIA_OK || raw == nullptr) {
            return; // nothing queued: a callback may trail the image an earlier one already took
        }
        // Declared after the lock: the image goes back to the reader before the mutex is released,
        // that is before stop() can delete the reader.
        const ndk::ImagePtr image(raw);
        const TimePoint acquired = Clock::now();
        if (state_ != State::Running) {
            return;
        }
        VideoFrameView frame;
        if (!mapImage(image.get(), frame)) {
            return;
        }
        frame.captureTime = acquired;
        frame.rotation = rotation_;
        callbacks_.onFrame(frame);
    }

    /// The device was disconnected or reported an error, or its session closed by itself.
    void onFailure() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == State::Starting) {
            failedEarly_ = true;
            return;
        }
        if (state_ != State::Running) {
            return;
        }
        state_ = State::Halted;
        running_.store(false);
        if (callbacks_.onError) {
            callbacks_.onError(RtcError::CaptureFailure);
        }
    }

    /// The NDK runs this on the thread that drops the last reference to the session, which is the
    /// thread of stop() when the source closes the session itself. The source always halts the run
    /// first, so onFailure() reports nothing in that case.
    void onSessionClosed() {
        sessionClosed_.store(true);
        onFailure();
    }

private:
    enum class State {
        Starting, ///< The session is being set up: images are discarded, a failure is remembered.
        Running,  ///< Images are delivered.
        Halted,   ///< Stopped, by stop() or by a failure: images are discarded.
        Closed,   ///< The reader is about to be deleted.
    };

    /// Describes `image` as a frame, without copying when the layout of its planes is one of the
    /// formats of PixelFormat. Returns false for an image that cannot be read safely.
    [[nodiscard]] bool mapImage(const AImage *image, VideoFrameView &frame) {
        ndk::ImageArea area;
        PlaneRef y;
        PlaneRef u;
        PlaneRef v;
        if (!ndk::imageArea(image, area) || !readPlane(image, 0, y) || !readPlane(image, 1, u) ||
            !readPlane(image, 2, v)) {
            return false;
        }
        if (y.pixelStride != 1 || u.pixelStride != v.pixelStride) {
            return false; // not a layout YUV_420_888 allows
        }

        // A camera normally fills its whole buffer, in which case `area` is the full image. When it
        // does set a crop rectangle, the planes are entered at its origin. Chroma is subsampled by
        // two, so an origin on an odd pixel is moved back to the even one before it.
        const int left = area.left & ~1;
        const int top = area.top & ~1;
        const int width = area.width + (area.left - left);
        const int height = area.height + (area.top - top);
        const int chromaWidth = (width + 1) / 2;
        const int chromaHeight = (height + 1) / 2;
        const int step = u.pixelStride;

        const std::int64_t yOffset = std::int64_t{top} * y.rowStride + left;
        const std::int64_t uOffset = std::int64_t{top / 2} * u.rowStride + std::int64_t{left / 2} * step;
        const std::int64_t vOffset = std::int64_t{top / 2} * v.rowStride + std::int64_t{left / 2} * step;
        // Bytes from the first to the last sample of one chroma row, both included.
        const std::int64_t chromaSpan = std::int64_t{chromaWidth - 1} * step + 1;
        if (y.rowStride < width || !covers(y, yOffset, height, width) ||
            !covers(u, uOffset, chromaHeight, chromaSpan) || !covers(v, vOffset, chromaHeight, chromaSpan)) {
            return false;
        }
        const std::uint8_t *uData = u.data + static_cast<std::ptrdiff_t>(uOffset);
        const std::uint8_t *vData = v.data + static_cast<std::ptrdiff_t>(vOffset);

        frame.width = width;
        frame.height = height;
        frame.planes[0] = VideoPlane{y.data + static_cast<std::ptrdiff_t>(yOffset), y.rowStride};

        // Truly planar chroma: the image is I420 as it stands.
        if (step == 1 && u.rowStride >= chromaWidth && v.rowStride >= chromaWidth) {
            frame.format = PixelFormat::I420;
            frame.planes[1] = VideoPlane{uData, u.rowStride};
            frame.planes[2] = VideoPlane{vData, v.rowStride};
            return true;
        }

        // A pixel stride of 2 nearly always means that the U and V planes are two views, one byte
        // apart, of a single interleaved buffer. Only then is the image NV12 or NV21 in place, and
        // only the addresses can tell: the plane that starts first names the format. The row read
        // from the first plane ends on a sample of the second one, which covers() checked above.
        if (step == 2 && u.rowStride == v.rowStride && u.rowStride >= chromaWidth * 2) {
            if (vData == uData + 1) {
                frame.format = PixelFormat::NV12; // U first: U,V,U,V...
                frame.planes[1] = VideoPlane{uData, u.rowStride};
                return true;
            }
            if (uData == vData + 1) {
                frame.format = PixelFormat::NV21; // V first: V,U,V,U...
                frame.planes[1] = VideoPlane{vData, v.rowStride};
                return true;
            }
        }

        // Anything else (two separate buffers of spaced samples, an unusual stride): the luma plane
        // is used in place and the chroma samples are gathered into two compact planes.
        const std::size_t chromaSize =
            static_cast<std::size_t>(chromaWidth) * static_cast<std::size_t>(chromaHeight);
        scratch_.resize(chromaSize * 2);
        std::uint8_t *uOut = scratch_.data();
        std::uint8_t *vOut = scratch_.data() + chromaSize;
        for (int row = 0; row < chromaHeight; ++row) {
            const std::uint8_t *uIn = uData + std::ptrdiff_t{row} * u.rowStride;
            const std::uint8_t *vIn = vData + std::ptrdiff_t{row} * v.rowStride;
            for (int column = 0; column < chromaWidth; ++column) {
                *uOut++ = uIn[std::ptrdiff_t{column} * step];
                *vOut++ = vIn[std::ptrdiff_t{column} * step];
            }
        }
        frame.format = PixelFormat::I420;
        frame.planes[1] = VideoPlane{scratch_.data(), chromaWidth};
        frame.planes[2] = VideoPlane{scratch_.data() + chromaSize, chromaWidth};
        return true;
    }

    std::mutex mutex_;
    State state_{State::Starting};
    bool failedEarly_{false};
    const VideoCaptureCallbacks callbacks_;
    const VideoRotation rotation_;
    std::vector<std::uint8_t> scratch_; ///< Chroma planes of the frames that had to be repacked.

    std::atomic<bool> running_{false};
    std::atomic<bool> sessionClosed_{false};
};

// ---------------------------------------------------------------------------------------------------
// NDK callbacks
// ---------------------------------------------------------------------------------------------------

[[nodiscard]] ndk::ContextRegistry<CameraRun> &runs() {
    // Never destroyed: an NDK thread may still call in while the process runs its static
    // destructors.
    static auto *const registry = new ndk::ContextRegistry<CameraRun>();
    return *registry;
}

/// Runs `function` on the run `context` stands for, if it still exists. Nothing may be thrown into
/// the C frames of the NDK, not even by the application's own callbacks.
template <class Function>
void withRun(void *context, Function &&function) noexcept {
    try {
        if (const std::shared_ptr<CameraRun> run = runs().find(context)) {
            function(*run);
        }
    } catch (...) {
    }
}

void onImageAvailable(void *context, AImageReader *reader) {
    withRun(context, [reader](CameraRun &run) { run.onImage(reader); });
}

void onDeviceDisconnected(void *context, ACameraDevice * /*device*/) {
    // Another application took the camera, the device policy disabled it, or it was unplugged.
    withRun(context, [](CameraRun &run) { run.onFailure(); });
}

void onDeviceError(void *context, ACameraDevice * /*device*/, int error) {
    ndk::logFailure("camera device", error);
    withRun(context, [](CameraRun &run) { run.onFailure(); });
}

void onSessionClosed(void *context, ACameraCaptureSession * /*session*/) {
    withRun(context, [](CameraRun &run) { run.onSessionClosed(); });
}

void onSessionStateIgnored(void * /*context*/, ACameraCaptureSession * /*session*/) {}

// ---------------------------------------------------------------------------------------------------
// Camera2Source
// ---------------------------------------------------------------------------------------------------

class Camera2Source final : public IVideoCaptureSource {
public:
    Camera2Source(std::string id, std::string name) noexcept : id_(std::move(id)), name_(std::move(name)) {}
    ~Camera2Source() override { release(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return CaptureKind::Camera; }

    [[nodiscard]] std::string name() const override {
        try {
            return name_;
        } catch (...) {
            return {};
        }
    }

    Status start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) override {
        if (!callbacks.onFrame) {
            return RtcError::InvalidArgument;
        }
        if (isRunning()) {
            return RtcError::InvalidState;
        }
        RtcError error = RtcError::InternalError;
        try {
            // A run that ended with onError is not running any more but still owns its NDK objects.
            release();
            error = open(format, std::move(callbacks));
        } catch (const std::bad_alloc &) {
            error = RtcError::OutOfMemory;
        } catch (...) {
            error = RtcError::InternalError;
        }
        if (error != RtcError::None) {
            release();
        }
        return error;
    }

    void stop() override { release(); }

    /// False again once the source stopped by itself and reported it through onError.
    [[nodiscard]] bool isRunning() const noexcept override { return run_ != nullptr && run_->isRunning(); }

private:
    /// The NDK objects of one run, in the order they are created.
    struct Pipeline {
        ManagerPtr manager;
        ndk::ImageReaderPtr reader;
        DevicePtr device;
        SessionOutputPtr output;
        OutputContainerPtr container;
        OutputTargetPtr target;
        RequestPtr request;
        SessionPtr session;

        // The NDK is handed pointers to these and does not promise to copy them.
        AImageReader_ImageListener listener{};
        ACameraDevice_StateCallbacks deviceCallbacks{};
        ACameraCaptureSession_stateCallbacks sessionCallbacks{};
    };

    /// Builds the pipeline into pipeline_ and starts the repeating request. On failure whatever was
    /// built stays in pipeline_ for release() to undo.
    [[nodiscard]] RtcError open(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) {
        const auto failed = [](const char *call, int status) {
            ndk::logFailure(call, status);
            return RtcError::CaptureFailure;
        };

        pipeline_.manager.reset(ACameraManager_create());
        if (pipeline_.manager == nullptr) {
            return RtcError::CaptureFailure;
        }
        ACameraManager *manager = pipeline_.manager.get();

        // Read again rather than kept from creation: an external camera may have been unplugged.
        CameraTraits traits;
        if (!readTraits(manager, id_.c_str(), traits)) {
            return RtcError::CaptureFailure;
        }
        const FrameSize *size = closestSize(traits.yuvSizes, format.width, format.height);
        if (size == nullptr) {
            return RtcError::CaptureFailure;
        }

        run_ = std::make_shared<CameraRun>(std::move(callbacks), traits.rotation);
        token_ = runs().insert(run_);

        // --- Image reader ---
        AImageReader *reader = nullptr;
        const media_status_t readerStatus =
            AImageReader_new(size->width, size->height, AIMAGE_FORMAT_YUV_420_888, kMaxImages, &reader);
        if (readerStatus != AMEDIA_OK || reader == nullptr) {
            return failed("AImageReader_new", readerStatus);
        }
        pipeline_.reader.reset(reader);

        pipeline_.listener.context = token_;
        pipeline_.listener.onImageAvailable = &onImageAvailable;
        ANativeWindow *window = nullptr; // owned by the reader
        if (AImageReader_setImageListener(reader, &pipeline_.listener) != AMEDIA_OK ||
            AImageReader_getWindow(reader, &window) != AMEDIA_OK || window == nullptr) {
            return failed("AImageReader_getWindow", AMEDIA_ERROR_UNKNOWN);
        }

        // --- Device ---
        pipeline_.deviceCallbacks.context = token_;
        pipeline_.deviceCallbacks.onDisconnected = &onDeviceDisconnected;
        pipeline_.deviceCallbacks.onError = &onDeviceError;
        ACameraDevice *device = nullptr;
        camera_status_t status =
            ACameraManager_openCamera(manager, id_.c_str(), &pipeline_.deviceCallbacks, &device);
        if (status != ACAMERA_OK || device == nullptr) {
            ndk::logFailure("ACameraManager_openCamera", status);
            // The application does not hold android.permission.CAMERA, or the user denied it.
            return status == ACAMERA_ERROR_PERMISSION_DENIED ? RtcError::NotSupported
                                                             : RtcError::CaptureFailure;
        }
        pipeline_.device.reset(device);

        // --- Session output: the window of the reader ---
        ACaptureSessionOutput *output = nullptr;
        status = ACaptureSessionOutput_create(window, &output);
        if (status != ACAMERA_OK || output == nullptr) {
            return failed("ACaptureSessionOutput_create", status);
        }
        pipeline_.output.reset(output);

        ACaptureSessionOutputContainer *container = nullptr;
        status = ACaptureSessionOutputContainer_create(&container);
        if (status != ACAMERA_OK || container == nullptr) {
            return failed("ACaptureSessionOutputContainer_create", status);
        }
        pipeline_.container.reset(container);
        status = ACaptureSessionOutputContainer_add(container, output);
        if (status != ACAMERA_OK) {
            return failed("ACaptureSessionOutputContainer_add", status);
        }

        // --- Request ---
        ACameraOutputTarget *target = nullptr;
        status = ACameraOutputTarget_create(window, &target);
        if (status != ACAMERA_OK || target == nullptr) {
            return failed("ACameraOutputTarget_create", status);
        }
        pipeline_.target.reset(target);

        // The record template favours a steady frame rate. Every camera that is not depth-only
        // supports it; the preview template is a fallback for the odd one that does not.
        ACaptureRequest *request = nullptr;
        status = ACameraDevice_createCaptureRequest(device, TEMPLATE_RECORD, &request);
        if (status != ACAMERA_OK || request == nullptr) {
            request = nullptr;
            status = ACameraDevice_createCaptureRequest(device, TEMPLATE_PREVIEW, &request);
        }
        if (status != ACAMERA_OK || request == nullptr) {
            return failed("ACameraDevice_createCaptureRequest", status);
        }
        pipeline_.request.reset(request);
        status = ACaptureRequest_addTarget(request, target);
        if (status != ACAMERA_OK) {
            return failed("ACaptureRequest_addTarget", status);
        }

        // A hint like the rest of the format: when it cannot be set, the range of the template
        // stays.
        if (const FpsRange *range = closestFpsRange(traits.fpsRanges, format.framesPerSecond)) {
            const std::int32_t bounds[2] = {range->min, range->max};
            (void)ACaptureRequest_setEntry_i32(request, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, bounds);
        }

        // --- Session ---
        pipeline_.sessionCallbacks.context = token_;
        pipeline_.sessionCallbacks.onClosed = &onSessionClosed;
        pipeline_.sessionCallbacks.onReady = &onSessionStateIgnored;
        pipeline_.sessionCallbacks.onActive = &onSessionStateIgnored;
        ACameraCaptureSession *session = nullptr;
        status = ACameraDevice_createCaptureSession(device, container, &pipeline_.sessionCallbacks, &session);
        if (status != ACAMERA_OK || session == nullptr) {
            return failed("ACameraDevice_createCaptureSession", status);
        }
        pipeline_.session.reset(session);

        status = ACameraCaptureSession_setRepeatingRequest(session, nullptr, 1, &request, nullptr);
        if (status != ACAMERA_OK) {
            return failed("ACameraCaptureSession_setRepeatingRequest", status);
        }

        // Frames are delivered from here on. A device that failed since it was opened makes the
        // whole start fail.
        return run_->activate() ? RtcError::None : RtcError::CaptureFailure;
    }

    /// Undoes open(), complete or not: stop repeating and close the session, close the device,
    /// delete the reader. Returns once no callback is running and none will run. Idempotent.
    void release() noexcept {
        if (run_ != nullptr) {
            run_->halt();
            // "Closed" means deleted by the NDK. It does not happen before the source closes the
            // session itself with the current implementation, but the API reserves the right.
            if (run_->sessionClosed()) {
                (void)pipeline_.session.release();
            }
        }
        pipeline_.session.reset();
        pipeline_.request.reset();
        pipeline_.target.reset();
        pipeline_.container.reset();
        pipeline_.output.reset();
        // Waits for the callback thread of the device: no onDisconnected or onError after this.
        pipeline_.device.reset();

        if (run_ != nullptr) {
            run_->close();
        }
        if (pipeline_.reader != nullptr) {
            (void)AImageReader_setImageListener(pipeline_.reader.get(), nullptr);
        }
        // Waits for the listener thread, which close() made unable to block on the reader.
        pipeline_.reader.reset();
        pipeline_.manager.reset();

        if (token_ != nullptr) {
            runs().erase(token_);
            token_ = nullptr;
        }
        run_.reset();
    }

    const std::string id_;
    const std::string name_;

    Pipeline pipeline_;
    std::shared_ptr<CameraRun> run_;
    void *token_{nullptr}; ///< What the NDK callbacks receive as context; resolves to run_.
};

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------

void enumerateCamera2Devices(std::vector<CaptureDeviceInfo> &devices) {
    try {
        const ManagerPtr manager(ACameraManager_create());
        std::vector<CameraEntry> cameras;
        if (manager == nullptr || scanCameras(manager.get(), cameras) != RtcError::None || cameras.empty()) {
            return;
        }
        const std::size_t preferred = defaultCamera(cameras);

        std::vector<CaptureDeviceInfo> found;
        found.reserve(cameras.size());
        for (std::size_t i = 0; i < cameras.size(); ++i) {
            CaptureDeviceInfo info;
            info.id = cameras[i].id;
            info.name = cameraName(cameras[i]);
            info.kind = CaptureKind::Camera;
            info.isDefault = i == preferred;
            // Sensors go far beyond what a call sends: the size announced is the largest one up to
            // 1080p, and stays 0 for a camera that only has larger ones.
            if (const FrameSize *size = largestSizeWithin(cameras[i].traits.yuvSizes, 1920, 1080)) {
                info.width = size->width;
                info.height = size->height;
            }
            found.push_back(std::move(info));
        }

        // Nothing throws once the room is reserved: `devices` is either complete or untouched.
        devices.reserve(devices.size() + found.size());
        for (CaptureDeviceInfo &info : found) {
            devices.push_back(std::move(info));
        }
    } catch (...) {
    }
}

Result<std::shared_ptr<IVideoCaptureSource>> createCamera2Source(const CameraCaptureOptions &options) {
    try {
        const ManagerPtr manager(ACameraManager_create());
        if (manager == nullptr) {
            return RtcError::CaptureFailure;
        }
        std::vector<CameraEntry> cameras;
        if (const RtcError error = scanCameras(manager.get(), cameras); error != RtcError::None) {
            return error;
        }

        const CameraEntry *chosen = nullptr;
        if (options.id.empty()) {
            if (cameras.empty()) {
                return RtcError::NotSupported;
            }
            chosen = &cameras[defaultCamera(cameras)];
        } else {
            for (const CameraEntry &camera : cameras) {
                if (camera.id == options.id) {
                    chosen = &camera;
                    break;
                }
            }
            if (chosen == nullptr) {
                return RtcError::InvalidArgument;
            }
        }
        std::shared_ptr<IVideoCaptureSource> source =
            std::make_shared<Camera2Source>(chosen->id, cameraName(*chosen));
        return source;
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    } catch (...) {
        return RtcError::InternalError;
    }
}

} // namespace cyrtc::detail
