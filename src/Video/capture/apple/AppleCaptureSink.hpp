#pragma once

/// @file AppleCaptureSink.hpp
/// State shared between an Apple capture source and the Objective-C delegate objects that feed it.
///
/// AVFoundation and ScreenCaptureKit call their delegates on dispatch queues, and may still do so for a
/// short while after the C++ source asked them to stop, or even after the source was destroyed. The
/// delegates therefore never point back at the source: they hold a shared AppleCaptureSink, which owns the
/// application callbacks and a one-way "armed" flag. Disarming the sink is what makes stop() final,
/// whatever the frameworks do afterwards.
///
/// One sink serves one capture session, from start() to stop(): a source that is started again creates a
/// new sink, so a late notification of the previous session cannot reach the callbacks of the new one.
///
/// Plain C++: no Objective-C type appears in this header.

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Types.hpp>
#include <CyRTC/Core/VideoFrame.hpp>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace cyrtc::detail {

/// Owns the callbacks of one capture session and serializes their invocation.
///
/// Both deliver functions hold the mutex while the application callback runs. That is deliberate:
/// disarm() takes the same mutex, so it returns only once no callback is running, and nothing can start
/// one afterwards. The sources also deliver from a single serial queue, which is what keeps the callbacks
/// on one thread at a time; the mutex is the part of the guarantee that does not depend on the framework.
class AppleCaptureSink {
public:
    explicit AppleCaptureSink(VideoCaptureCallbacks callbacks) : callbacks_(std::move(callbacks)) {}

    AppleCaptureSink(const AppleCaptureSink &) = delete;
    AppleCaptureSink &operator=(const AppleCaptureSink &) = delete;

    /// True until disarm() or deliverError().
    [[nodiscard]] bool isArmed() const noexcept { return armed_.load(std::memory_order_acquire); }

    /// True once the session reported an error by itself.
    [[nodiscard]] bool hasFailed() const noexcept { return failed_.load(std::memory_order_acquire); }

    /// Hands one frame to onFrame, unless the sink is disarmed.
    void deliverFrame(const VideoFrameView &frame) noexcept {
        VideoCaptureCallbacks retired; // Destroyed after the lock is released.
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!isArmed()) {
                return;
            }
            invokeGuarded([&] { callbacks_.onFrame(frame); });
            retireIfDisarmed(retired);
        }
    }

    /// Reports that the session stopped by itself. One-shot: it disarms the sink first, because the
    /// contract of onError is that no frame follows.
    void deliverError(RtcError reason) noexcept {
        VideoCaptureCallbacks retired;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!isArmed()) {
                return;
            }
            armed_.store(false, std::memory_order_release);
            failed_.store(true, std::memory_order_release);
            if (callbacks_.onError) {
                invokeGuarded([&] { callbacks_.onError(reason); });
            }
            retireIfDisarmed(retired);
        }
    }

    /// Stops every delivery. Returns once no callback is running; none will run afterwards.
    ///
    /// @return false when it is called from inside a callback of this very sink. The interface forbids
    ///         that (stop() from a callback), and the guarantee above cannot hold in that case: the
    ///         callback is still on the stack. The sink is disarmed all the same, and the caller must not
    ///         wait for the delivery queue, which would deadlock.
    bool disarm() noexcept {
        if (deliveringThread_.load(std::memory_order_acquire) == std::this_thread::get_id()) {
            // The mutex is held further up this very stack. The callbacks cannot be destroyed while one
            // of them is running: the deliver function retires them when the callback returns.
            armed_.store(false, std::memory_order_release);
            return false;
        }
        VideoCaptureCallbacks retired;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            armed_.store(false, std::memory_order_release);
            retired = std::exchange(callbacks_, {});
        }
        return true;
    }

private:
    template <class Call>
    void invokeGuarded(Call &&call) noexcept {
        deliveringThread_.store(std::this_thread::get_id(), std::memory_order_release);
        try {
            call();
        } catch (...) {
            // An exception of the application must not unwind into a dispatch queue. In Objective-C++ this
            // handler also stops an NSException raised by the callback.
        }
        deliveringThread_.store(std::thread::id{}, std::memory_order_release);
    }

    /// Releases what the callbacks captured as soon as they can no longer be called, without waiting
    /// for the source to be stopped or destroyed. Called with the mutex held.
    void retireIfDisarmed(VideoCaptureCallbacks &retired) noexcept {
        if (!isArmed()) {
            retired = std::exchange(callbacks_, {});
        }
    }

    std::mutex mutex_;
    VideoCaptureCallbacks callbacks_;
    std::atomic<bool> armed_{true};
    std::atomic<bool> failed_{false};
    std::atomic<std::thread::id> deliveringThread_{};
};

/// The sink of the session a source is running, if any.
///
/// isRunning() may be asked from a callback while another thread stops the source; the slot makes that
/// read safe without making the whole source lock-protected.
class AppleCaptureSinkSlot {
public:
    void set(std::shared_ptr<AppleCaptureSink> sink) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        sink_.swap(sink);
    }

    [[nodiscard]] std::shared_ptr<AppleCaptureSink> get() const noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        return sink_;
    }

    /// Empties the slot and returns what it held.
    [[nodiscard]] std::shared_ptr<AppleCaptureSink> take() noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(sink_, nullptr);
    }

    /// True while a session is delivering frames: started, not stopped, and not failed by itself.
    [[nodiscard]] bool isArmed() const noexcept {
        const std::shared_ptr<AppleCaptureSink> sink = get();
        return sink != nullptr && sink->isArmed();
    }

private:
    mutable std::mutex mutex_;
    std::shared_ptr<AppleCaptureSink> sink_;
};

/// The frame rate a source asks the system for: the request, or 30 when it is not a positive number
/// (which also covers NaN), kept inside a range the capture frameworks accept.
[[nodiscard]] inline double sanitizeFrameRate(float framesPerSecond) noexcept {
    const double rate = static_cast<double>(framesPerSecond);
    if (!(rate > 0.0)) {
        return 30.0;
    }
    return std::clamp(rate, 1.0, 240.0);
}

} // namespace cyrtc::detail
