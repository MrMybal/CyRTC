#pragma once

/// @file NdkSupport.hpp
/// Pieces shared by the two Android capture sources: owning handles for the image reader, the table
/// that routes an NDK callback back to a live object, and the valid area of an image.

#include <android/log.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace cyrtc::detail::ndk {

struct ImageReaderDeleter {
    void operator()(AImageReader *reader) const noexcept { AImageReader_delete(reader); }
};
struct ImageDeleter {
    void operator()(AImage *image) const noexcept { AImage_delete(image); }
};

/// Deleting a reader stops its listener thread and waits for it, so the listener must never be
/// blocked on something the deleting thread holds, nor be inside an AImageReader_* call that the
/// deleting thread could not let finish. Each source documents how it guarantees that.
using ImageReaderPtr = std::unique_ptr<AImageReader, ImageReaderDeleter>;
using ImagePtr = std::unique_ptr<AImage, ImageDeleter>;

/// One line in logcat for an NDK call that failed: the status code is the only clue there is when a
/// capture does not start on some device, and RtcError cannot carry it.
inline void logFailure(const char *call, int status) noexcept {
    __android_log_print(ANDROID_LOG_WARN, "CyRTC", "capture: %s failed (%d)", call, status);
}

/// Turns the `void *context` of an NDK callback back into a live object.
///
/// Handing the NDK a raw object pointer would make every callback that arrives late a
/// use-after-free, and some can: the onClosed callback of a camera capture session runs on whatever
/// thread drops the last reference to the session, which may be after ACameraDevice_close()
/// returned. The context is therefore a token, a number that is never reused: a token that was
/// erased resolves to nothing, and the shared_ptr keeps the target alive for a callback that
/// resolved it just before the erasure.
template <class T>
class ContextRegistry {
public:
    /// Registers `target` and returns its token. May throw std::bad_alloc.
    [[nodiscard]] void *insert(std::shared_ptr<T> target) {
        const std::lock_guard<std::mutex> lock(mutex_);
        // Starts at 1 so that no token is a null pointer. Wrapping would take 2^32 starts.
        const std::uintptr_t key = ++last_;
        targets_.emplace(key, std::move(target));
        return reinterpret_cast<void *>(key);
    }

    void erase(void *token) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        targets_.erase(reinterpret_cast<std::uintptr_t>(token));
    }

    /// The target of `token`, or nullptr when it was erased.
    [[nodiscard]] std::shared_ptr<T> find(void *token) {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto found = targets_.find(reinterpret_cast<std::uintptr_t>(token));
        return found != targets_.end() ? found->second : nullptr;
    }

private:
    std::mutex mutex_;
    std::uintptr_t last_{0};
    std::unordered_map<std::uintptr_t, std::shared_ptr<T>> targets_;
};

/// A rectangle of pixels inside an image buffer.
struct ImageArea {
    int left{0};
    int top{0};
    int width{0};
    int height{0};
};

/// The part of an image that holds valid pixels: its crop rectangle when the producer set one that
/// lies inside the buffer, the whole buffer otherwise (an unset or inconsistent rectangle is
/// ignored rather than trusted). Returns false when the image reports no size.
[[nodiscard]] inline bool imageArea(const AImage *image, ImageArea &area) noexcept {
    std::int32_t width = 0;
    std::int32_t height = 0;
    if (AImage_getWidth(image, &width) != AMEDIA_OK || AImage_getHeight(image, &height) != AMEDIA_OK ||
        width <= 0 || height <= 0) {
        return false;
    }
    area = ImageArea{0, 0, width, height};

    AImageCropRect crop{};
    if (AImage_getCropRect(image, &crop) == AMEDIA_OK && crop.left >= 0 && crop.top >= 0 &&
        crop.right > crop.left && crop.bottom > crop.top && crop.right <= width && crop.bottom <= height) {
        area = ImageArea{crop.left, crop.top, crop.right - crop.left, crop.bottom - crop.top};
    }
    return true;
}

} // namespace cyrtc::detail::ndk
