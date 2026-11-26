#pragma once

/// @file WindowsCaptureCommon.hpp
/// Helpers shared by the Windows capture sources: string conversion, COM initialisation, waiting
/// primitives, frame pacing, and the start/stop state machine every source follows.
///
/// Private to src/Video/capture/windows: this header includes <windows.h> and must never be reached
/// from a public header.

#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>

#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/Types.hpp>
#include <CyRTC/Core/VideoFrame.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace cyrtc::detail::win {

// ---------------------------------------------------------------------------------------------------
// Strings
// ---------------------------------------------------------------------------------------------------

/// UTF-16 to UTF-8. Unpaired surrogates become U+FFFD; an empty string is returned on failure.
[[nodiscard]] inline std::string wideToUtf8(std::wstring_view wide) {
    if (wide.empty() || wide.size() > static_cast<std::size_t>(INT_MAX)) {
        return {};
    }
    const int wideLength = static_cast<int>(wide.size());
    const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideLength, nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(length), '\0');
    const int written =
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideLength, utf8.data(), length, nullptr, nullptr);
    utf8.resize(static_cast<std::size_t>(written > 0 ? written : 0));
    return utf8;
}

/// UTF-8 to UTF-16. An empty string is returned when the input is not valid UTF-8, so that a
/// malformed identifier matches no device instead of matching a mangled one.
[[nodiscard]] inline std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty() || utf8.size() > static_cast<std::size_t>(INT_MAX)) {
        return {};
    }
    const int utf8Length = static_cast<int>(utf8.size());
    const int length =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), utf8Length, nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    const int written =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), utf8Length, wide.data(), length);
    wide.resize(static_cast<std::size_t>(written > 0 ? written : 0));
    return wide;
}

// ---------------------------------------------------------------------------------------------------
// COM
// ---------------------------------------------------------------------------------------------------

/// Enters the multithreaded apartment for the lifetime of the object.
///
/// The host may already have initialised COM on the calling thread with another apartment model
/// (RPC_E_CHANGED_MODE): COM is usable all the same, and since that initialisation is not ours it is
/// not undone here.
class ComApartment {
public:
    ComApartment() noexcept : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment() {
        if (owned()) {
            CoUninitialize();
        }
    }

    ComApartment(const ComApartment &) = delete;
    ComApartment &operator=(const ComApartment &) = delete;

    /// True when COM can be used on this thread, whoever initialised it.
    [[nodiscard]] bool usable() const noexcept { return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE; }

    /// True when the destructor will balance the initialisation.
    [[nodiscard]] bool owned() const noexcept { return SUCCEEDED(result_); }

private:
    HRESULT result_;
};

// ---------------------------------------------------------------------------------------------------
// Waiting
// ---------------------------------------------------------------------------------------------------

/// A Win32 event object.
class Event {
public:
    explicit Event(bool manualReset) noexcept
        : handle_(CreateEventW(nullptr, manualReset ? TRUE : FALSE, FALSE, nullptr)) {}
    ~Event() {
        if (handle_ != nullptr) {
            CloseHandle(handle_);
        }
    }

    Event(const Event &) = delete;
    Event &operator=(const Event &) = delete;

    [[nodiscard]] bool valid() const noexcept { return handle_ != nullptr; }
    [[nodiscard]] HANDLE handle() const noexcept { return handle_; }
    void set() const noexcept { SetEvent(handle_); }
    void reset() const noexcept { ResetEvent(handle_); }
    [[nodiscard]] bool isSet() const noexcept { return WaitForSingleObject(handle_, 0) == WAIT_OBJECT_0; }

private:
    HANDLE handle_;
};

/// Why DeadlineTimer::wait() returned.
enum class Wake {
    Stop,     ///< The stop event is set. Wins over the other reasons.
    Signal,   ///< The optional second handle is signalled.
    Deadline, ///< The delay elapsed.
    Failed,   ///< The wait itself failed, which leaves nothing sensible to do but give up.
};

/// Interruptible sleep with sub-tick precision.
///
/// A plain wait timeout is rounded up to the scheduler tick (15.6 ms unless some process raised the
/// timer resolution), which is half a frame at 30 fps. A high-resolution waitable timer (Windows 10
/// 1803) is not bound to the tick; older systems fall back to a normal timer, then to the timeout.
class DeadlineTimer {
public:
    DeadlineTimer() noexcept {
#ifdef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
        handle_ =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
        if (handle_ == nullptr) {
            handle_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        }
    }
    ~DeadlineTimer() {
        if (handle_ != nullptr) {
            CloseHandle(handle_);
        }
    }

    DeadlineTimer(const DeadlineTimer &) = delete;
    DeadlineTimer &operator=(const DeadlineTimer &) = delete;

    /// Blocks until `stop` is set, `signal` (may be null) is signalled, or `delay` has elapsed.
    /// A delay that is zero or negative only polls the handles.
    [[nodiscard]] Wake wait(HANDLE stop, HANDLE signal, Clock::duration delay) const noexcept {
        HANDLE handles[3] = {stop, nullptr, nullptr};
        DWORD count = 1;
        if (signal != nullptr) {
            handles[count++] = signal;
        }

        DWORD timeout = 0;
        if (delay > Clock::duration::zero()) {
            // Relative due times are negative, in units of 100 ns.
            using Ticks = std::chrono::duration<LONGLONG, std::ratio<1, 10'000'000>>;
            LARGE_INTEGER due{};
            due.QuadPart = -std::max<LONGLONG>(std::chrono::duration_cast<Ticks>(delay).count(), 1);
            if (handle_ != nullptr && SetWaitableTimer(handle_, &due, 0, nullptr, nullptr, FALSE) != FALSE) {
                // Arming the timer also clears a signalled state left by an earlier wait that
                // returned for another reason.
                handles[count++] = handle_;
                timeout = INFINITE;
            } else {
                const auto milliseconds = std::chrono::ceil<std::chrono::milliseconds>(delay).count();
                timeout = static_cast<DWORD>(std::min<long long>(milliseconds, 60'000));
            }
        }

        const DWORD result = WaitForMultipleObjects(count, handles, FALSE, timeout);
        if (result == WAIT_TIMEOUT) {
            return Wake::Deadline;
        }
        if (result >= WAIT_OBJECT_0 + count) { // WAIT_FAILED, WAIT_ABANDONED_x
            return Wake::Failed;
        }
        const DWORD index = result - WAIT_OBJECT_0;
        if (index == 0) {
            return Wake::Stop;
        }
        return handles[index] == signal ? Wake::Signal : Wake::Deadline;
    }

private:
    HANDLE handle_{nullptr};
};

// ---------------------------------------------------------------------------------------------------
// Pacing
// ---------------------------------------------------------------------------------------------------

/// How often a source whose picture did not change delivers it again. A desktop or a window can stay
/// still for minutes; an encoder that joins late, or that just lost a key frame, still needs input.
inline constexpr std::chrono::milliseconds kIdleRepeatInterval{250};

/// Duration of one frame at the requested rate. A rate that is not a positive number selects 30 fps;
/// the rest is clamped to a range a capture loop can honour.
[[nodiscard]] inline Clock::duration frameInterval(float framesPerSecond) noexcept {
    double rate = 30.0;
    if (framesPerSecond > 0.0F) { // false for NaN as well
        rate = std::min(std::max(static_cast<double>(framesPerSecond), 1.0), 240.0);
    }
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / rate));
}

/// Spaces deliveries one frame interval apart without accumulating drift.
class FramePacer {
public:
    explicit FramePacer(float framesPerSecond) noexcept
        : interval_(frameInterval(framesPerSecond)), nextDue_(Clock::now()) {}

    [[nodiscard]] bool isDue(TimePoint now) const noexcept { return now >= nextDue_; }
    [[nodiscard]] Clock::duration untilDue(TimePoint now) const noexcept { return nextDue_ - now; }

    /// Records a delivery made at `now`. Deadlines stay on a fixed grid while the source keeps up,
    /// so a late wake-up does not shift the following frames; after a pause the grid restarts from
    /// `now` instead of allowing a burst.
    void advance(TimePoint now) noexcept {
        nextDue_ += interval_;
        if (nextDue_ <= now) {
            nextDue_ = now + interval_;
        }
    }

private:
    Clock::duration interval_;
    TimePoint nextDue_;
};

// ---------------------------------------------------------------------------------------------------
// Start/stop state machine
// ---------------------------------------------------------------------------------------------------

/// Implements the IVideoCaptureSource threading contract once for the three Windows sources.
///
/// Each start() creates one capture thread that opens the device, captures and closes the device:
/// every operating-system object lives on that thread, which is also the only one that ever invokes
/// the callbacks. start() waits until the device is open, so that it can return the error itself.
///
/// A concrete source implements run() and must call stop() from its own destructor: by the time
/// this base class is destroyed, the object run() works on is already gone.
class ThreadedCaptureSource : public IVideoCaptureSource {
public:
    ~ThreadedCaptureSource() override = default;

    Status start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) final {
        if (!callbacks.onFrame) {
            return RtcError::InvalidArgument;
        }
        if (running_.load()) {
            return RtcError::InvalidState;
        }
        if (!stopEvent_.valid() || !startEvent_.valid()) {
            return RtcError::InternalError;
        }
        if (thread_.joinable()) {
            // The previous capture ended by itself (onError): its thread is finishing or finished.
            if (thread_.get_id() == std::this_thread::get_id()) {
                return RtcError::InvalidState; // start() from a callback, which the contract forbids
            }
            thread_.join();
        }

        callbacks_ = std::move(callbacks);
        stopEvent_.reset();
        startEvent_.reset();
        opened_ = false;
        try {
            thread_ = std::thread([this, format] { threadMain(format); });
        } catch (...) { // std::system_error: the system is out of threads
            callbacks_ = {};
            return RtcError::CaptureFailure;
        }

        WaitForSingleObject(startEvent_.handle(), INFINITE);
        const RtcError result = startResult_.load();
        if (result != RtcError::None) {
            thread_.join();
            callbacks_ = {};
            return result;
        }
        return {};
    }

    void stop() final {
        if (!thread_.joinable()) {
            return;
        }
        stopEvent_.set();
        if (thread_.get_id() == std::this_thread::get_id()) {
            // stop() from a callback, which the contract forbids. Joining would deadlock; the
            // capture ends as soon as the callback returns.
            return;
        }
        thread_.join();
        running_.store(false);
        callbacks_ = {}; // lets go of whatever the application captured in its handlers
    }

    [[nodiscard]] bool isRunning() const noexcept final { return running_.load(); }

protected:
    ThreadedCaptureSource() = default;

    /// Body of the capture thread. Opens the device and calls notifyStarted(), then captures until
    /// stopRequested().
    ///
    /// @return RtcError::None when it stopped because it was asked to. An error returned before
    ///         notifyStarted() becomes the result of start(); returned after, it is reported through
    ///         onError.
    [[nodiscard]] virtual RtcError run(const VideoCaptureFormat &format) = 0;

    /// Tells start() that the device is open. Call at most once per run().
    void notifyStarted() noexcept {
        opened_ = true;
        running_.store(true);
        startResult_.store(RtcError::None);
        startEvent_.set();
    }

    [[nodiscard]] bool stopRequested() const noexcept { return stopEvent_.isSet(); }

    /// Manual-reset event set by stop(), for the waits of the capture loop.
    [[nodiscard]] HANDLE stopEvent() const noexcept { return stopEvent_.handle(); }

    /// Hands a frame to the application, unless stop() is already waiting for the thread.
    void deliver(const VideoFrameView &frame) noexcept {
        if (stopRequested()) {
            return;
        }
        try {
            callbacks_.onFrame(frame);
        } catch (...) {
            // A handler must not throw. Unwinding through the capture loop would leave a texture
            // mapped or a device frame acquired, so the exception stops here.
        }
    }

private:
    void threadMain(const VideoCaptureFormat &format) noexcept {
        RtcError outcome = RtcError::InternalError;
        try {
            outcome = run(format);
        } catch (const std::bad_alloc &) {
            outcome = RtcError::OutOfMemory;
        } catch (...) {
            outcome = RtcError::InternalError;
        }

        if (!opened_) {
            startResult_.store(outcome != RtcError::None ? outcome : RtcError::InternalError);
            startEvent_.set();
            return;
        }

        // Cleared before onError so that the handler already sees a stopped source.
        running_.store(false);
        if (outcome != RtcError::None && !stopRequested() && callbacks_.onError) {
            try {
                callbacks_.onError(outcome);
            } catch (...) {
            }
        }
    }

    Event stopEvent_{true};
    Event startEvent_{true};
    std::atomic<RtcError> startResult_{RtcError::None};
    std::atomic<bool> running_{false};
    bool opened_{false};              // written by start() before the thread exists, then by the thread
    VideoCaptureCallbacks callbacks_; // written by start()/stop() while no capture thread runs
    std::thread thread_;
};

} // namespace cyrtc::detail::win
