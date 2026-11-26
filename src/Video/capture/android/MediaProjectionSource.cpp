/// @file MediaProjectionSource.cpp
/// The sink of a MediaProjection virtual display: an RGBA AImageReader and the thread that hands
/// its images to the application.
///
/// Threads. The listener of the reader only raises a flag; a thread owned by the source takes the
/// images out and delivers them. Delivering straight from the listener would be shorter but could
/// not pace the frames correctly: a display refreshes faster than most requested frame rates, a
/// frame that arrives too early would have to be dropped on the spot, and when it is the last one
/// before the screen goes still, the application would keep an outdated picture until the next
/// change. The thread holds such a frame back and delivers it when it falls due, unless a newer one
/// replaces it first.
///
/// It also keeps the reader simple to delete: AImageReader_delete() waits for the listener thread
/// while holding the reader's lock, which is safe only because the listener never calls into the
/// reader.

#include "MediaProjectionSource.hpp"

#include "NdkSupport.hpp"

#include <android/api-level.h>
#include <android/native_window.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>

namespace cyrtc::detail {
namespace {

constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 720;
constexpr float kDefaultFramesPerSecond = 30.0F;

/// The frame held back for pacing, plus the two acquireLatestImage needs to skip to the newest.
constexpr std::int32_t kMaxImages = 3;

/// ANativeWindow_toSurface() appeared in Android 8.0.
constexpr int kFirstApiLevelWithToSurface = 26;

/// How the listener of the reader wakes the capture thread. Shared, and reached through a
/// ContextRegistry, so that a listener call the NDK delivers late touches nothing that is gone.
struct Wakeup {
    std::mutex mutex;
    std::condition_variable changed;
    bool imageQueued{false};
    bool stopRequested{false};
};

[[nodiscard]] ndk::ContextRegistry<Wakeup> &wakeups() {
    // Never destroyed: an NDK thread may still call in while the process runs its static
    // destructors.
    static auto *const registry = new ndk::ContextRegistry<Wakeup>();
    return *registry;
}

void onImageAvailable(void *context, AImageReader * /*reader*/) {
    try {
        if (const std::shared_ptr<Wakeup> wakeup = wakeups().find(context)) {
            {
                const std::lock_guard<std::mutex> lock(wakeup->mutex);
                wakeup->imageQueued = true;
            }
            wakeup->changed.notify_one();
        }
    } catch (...) {
        // Nothing may be thrown into the C frames of the NDK.
    }
}

class MediaProjectionSource final : public IVideoCaptureSource {
public:
    MediaProjectionSource() = default;
    ~MediaProjectionSource() override { release(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return CaptureKind::Screen; }

    [[nodiscard]] std::string name() const override { return "Screen"; } // short enough never to allocate

    Status start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) override {
        if (!callbacks.onFrame) {
            return RtcError::InvalidArgument;
        }
        if (isRunning()) {
            return RtcError::InvalidState;
        }
        RtcError error = RtcError::InternalError;
        try {
            // A capture thread that gave up (see captureLoop) leaves its objects behind.
            release();
            error = open(format, std::move(callbacks));
        } catch (const std::bad_alloc &) {
            error = RtcError::OutOfMemory;
        } catch (...) {
            error = RtcError::InternalError; // std::system_error: the thread could not be created
        }
        if (error != RtcError::None) {
            release();
        }
        return error;
    }

    void stop() override { release(); }

    [[nodiscard]] bool isRunning() const noexcept override { return running_.load(); }

    /// The window of the reader between start() and stop(), nullptr otherwise.
    [[nodiscard]] void *surface() const noexcept { return surface_.load(); }

private:
    [[nodiscard]] RtcError open(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) {
        int width = format.width;
        int height = format.height;
        if (width <= 0 || height <= 0) {
            // A reader has no native size to fall back on: its size is what the application then
            // gives to createVirtualDisplay(), and the system scales the screen to it.
            width = kDefaultWidth;
            height = kDefaultHeight;
        }
        float framesPerSecond = format.framesPerSecond;
        if (!(framesPerSecond > 0.0F)) { // also catches NaN
            framesPerSecond = kDefaultFramesPerSecond;
        }
        // The lower bound keeps the interval finite.
        framesPerSecond = std::max(framesPerSecond, 0.1F);
        interval_ = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(1.0 / static_cast<double>(framesPerSecond)));

        callbacks_ = std::move(callbacks);
        wakeup_ = std::make_shared<Wakeup>();
        token_ = wakeups().insert(wakeup_);

        AImageReader *reader = nullptr;
        const media_status_t status =
            AImageReader_new(width, height, AIMAGE_FORMAT_RGBA_8888, kMaxImages, &reader);
        if (status != AMEDIA_OK || reader == nullptr) {
            ndk::logFailure("AImageReader_new", status);
            return RtcError::CaptureFailure;
        }
        reader_.reset(reader);

        listener_.context = token_;
        listener_.onImageAvailable = &onImageAvailable;
        ANativeWindow *window = nullptr; // owned by the reader
        if (AImageReader_setImageListener(reader, &listener_) != AMEDIA_OK ||
            AImageReader_getWindow(reader, &window) != AMEDIA_OK || window == nullptr) {
            ndk::logFailure("AImageReader_getWindow", AMEDIA_ERROR_UNKNOWN);
            return RtcError::CaptureFailure;
        }

        worker_ = std::thread(&MediaProjectionSource::captureLoop, this);
        surface_.store(window);
        running_.store(true);
        return RtcError::None;
    }

    /// Undoes open(), complete or not. Returns once no callback is running and none will run.
    /// Idempotent.
    void release() noexcept {
        surface_.store(nullptr);
        running_.store(false);

        if (worker_.joinable()) {
            {
                const std::lock_guard<std::mutex> lock(wakeup_->mutex);
                wakeup_->stopRequested = true;
            }
            wakeup_->changed.notify_all();
            // Returns once the callback in progress, if any, has returned. The thread gives its
            // images back to the reader before it ends.
            worker_.join();
        }

        if (reader_ != nullptr) {
            (void)AImageReader_setImageListener(reader_.get(), nullptr);
        }
        // Abandons the buffer queue: a virtual display still attached to the surface simply stops
        // being able to render into it.
        reader_.reset();

        if (token_ != nullptr) {
            wakeups().erase(token_);
            token_ = nullptr;
        }
        wakeup_.reset();
        callbacks_ = VideoCaptureCallbacks{}; // lets go of whatever the application's callbacks captured
    }

    /// Body of the capture thread: takes every image out of the reader as soon as it is queued,
    /// keeps the newest one, and delivers it no more often than once per interval_.
    void captureLoop() noexcept {
        try {
            Wakeup &wakeup = *wakeup_;
            ndk::ImagePtr pending; // the newest image, not delivered yet
            TimePoint pendingSince{};
            TimePoint nextDue = Clock::now();

            std::unique_lock<std::mutex> lock(wakeup.mutex);
            for (;;) {
                const auto woken = [&wakeup] { return wakeup.stopRequested || wakeup.imageQueued; };
                if (pending != nullptr) {
                    wakeup.changed.wait_until(lock, nextDue, woken);
                } else {
                    wakeup.changed.wait(lock, woken);
                }
                if (wakeup.stopRequested) {
                    break;
                }
                const bool imageQueued = std::exchange(wakeup.imageQueued, false);

                // Unlocked: the listener must never wait for the application's callback.
                lock.unlock();
                if (imageQueued) {
                    // Taken out at once, due or not: a queue left full would make the system skip
                    // the following frames, the last one included.
                    AImage *raw = nullptr;
                    if (AImageReader_acquireLatestImage(reader_.get(), &raw) == AMEDIA_OK && raw != nullptr) {
                        pending.reset(raw);
                        pendingSince = Clock::now();
                    }
                }
                if (pending != nullptr) {
                    const TimePoint now = Clock::now();
                    if (now >= nextDue) {
                        deliver(pending.get(), pendingSince);
                        pending.reset();
                        // Paced on the schedule rather than on `now`, so that a late delivery does
                        // not lower the average rate; restarted after a pause.
                        nextDue += interval_;
                        if (nextDue < now) {
                            nextDue = now + interval_;
                        }
                    }
                }
                lock.lock();
            }
        } catch (...) {
            // Only a failing mutex or condition variable gets here. The source cannot go on:
            // it reports that it stopped and waits for stop() to collect the thread.
            running_.store(false);
            try {
                if (callbacks_.onError) {
                    callbacks_.onError(RtcError::InternalError);
                }
            } catch (...) {
            }
        }
    }

    void deliver(const AImage *image, TimePoint acquired) noexcept {
        ndk::ImageArea area;
        std::uint8_t *data = nullptr;
        int length = 0;
        std::int32_t rowStride = 0;
        if (!ndk::imageArea(image, area) || AImage_getPlaneData(image, 0, &data, &length) != AMEDIA_OK ||
            AImage_getPlaneRowStride(image, 0, &rowStride) != AMEDIA_OK || data == nullptr) {
            return;
        }
        // The system fills the whole buffer, in which case `area` is the full image; a crop
        // rectangle, should one be set, is entered at its origin.
        const std::int64_t offset = std::int64_t{area.top} * rowStride + std::int64_t{area.left} * 4;
        const std::int64_t rowBytes = std::int64_t{area.width} * 4;
        if (rowStride < rowBytes || offset + std::int64_t{area.height - 1} * rowStride + rowBytes > length) {
            return;
        }

        VideoFrameView frame;
        frame.format = PixelFormat::RGBA;
        frame.width = area.width;
        frame.height = area.height;
        frame.planes[0] = VideoPlane{data + static_cast<std::ptrdiff_t>(offset), rowStride};
        frame.captureTime = acquired;
        try {
            callbacks_.onFrame(frame);
        } catch (...) {
            // An exception of the application must not end the capture thread.
        }
    }

    ndk::ImageReaderPtr reader_;
    AImageReader_ImageListener listener_{}; ///< The NDK is handed a pointer to it.
    std::shared_ptr<Wakeup> wakeup_;
    void *token_{nullptr}; ///< What the listener receives as context; resolves to wakeup_.

    // Written by start() before the thread exists, read by the thread only.
    VideoCaptureCallbacks callbacks_;
    Clock::duration interval_{};

    std::thread worker_;
    std::atomic<void *> surface_{nullptr};
    std::atomic<bool> running_{false};
};

} // namespace

bool mediaProjectionAvailable() noexcept {
    return android_get_device_api_level() >= kFirstApiLevelWithToSurface;
}

Result<std::shared_ptr<IVideoCaptureSource>>
createMediaProjectionSource(const ScreenCaptureOptions &options) {
    if (!mediaProjectionAvailable()) {
        return RtcError::NotSupported;
    }
    if (!options.id.empty()) {
        return RtcError::InvalidArgument;
    }
    // options.captureCursor has no equivalent here: whether a pointer is drawn into the virtual
    // display is decided by the system.
    try {
        std::shared_ptr<IVideoCaptureSource> source = std::make_shared<MediaProjectionSource>();
        return source;
    } catch (const std::bad_alloc &) {
        return RtcError::OutOfMemory;
    } catch (...) {
        return RtcError::InternalError;
    }
}

void *mediaProjectionSurface(const std::shared_ptr<IVideoCaptureSource> &source) noexcept {
    // RTTI tells this file's sources from every other one, including sources the application
    // implemented itself.
    const auto *screen = dynamic_cast<const MediaProjectionSource *>(source.get());
    return screen != nullptr ? screen->surface() : nullptr;
}

} // namespace cyrtc::detail
