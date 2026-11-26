/// @file ScreenCaptureKitSource.mm
/// Display and window capture with ScreenCaptureKit (macOS 12.3 and later).
///
/// Threading. Every source owns one serial dispatch queue. ScreenCaptureKit delivers the samples on it,
/// and the "stream stopped" delegate call, which arrives on a queue of the framework, is re-posted to
/// it: onFrame and onError therefore never overlap, and never run on the thread that calls start() or
/// stop(). The delegate object does not know the C++ source; it only holds the AppleCaptureSink of its
/// session (see AppleCaptureSink.hpp).
///
/// Availability. The file builds with a deployment target older than macOS 12.3: everything that names a
/// ScreenCaptureKit type is marked API_AVAILABLE(macos(12.3)) and is only reached through the
/// `@available` checks of the three entry points at the bottom of the file.
///
/// Compile with ARC (-fobjc-arc).

#include "ScreenCaptureKitSource.hpp"

#include <TargetConditionals.h>

#if TARGET_OS_OSX && __has_include(<ScreenCaptureKit/ScreenCaptureKit.h>)
#    define CYRTC_HAS_SCREENCAPTUREKIT 1
#else
#    define CYRTC_HAS_SCREENCAPTUREKIT 0
#endif

#if CYRTC_HAS_SCREENCAPTUREKIT

#    include "AppleCaptureSink.hpp"

#    import <CoreGraphics/CoreGraphics.h>
#    import <CoreMedia/CoreMedia.h>
#    import <CoreVideo/CoreVideo.h>
#    import <Foundation/Foundation.h>
#    import <ScreenCaptureKit/ScreenCaptureKit.h>

#    include <algorithm>
#    include <charconv>
#    include <cmath>
#    include <cstddef>
#    include <cstdint>
#    include <iterator>
#    include <memory>
#    include <mutex>
#    include <new>
#    include <string>
#    include <string_view>
#    include <system_error>
#    include <utility>
#    include <vector>

#    include <unistd.h>

#    if !__has_feature(objc_arc)
#        error "ScreenCaptureKitSource.mm must be compiled with ARC (-fobjc-arc)"
#    endif

// ---------------------------------------------------------------------------------------------------
// Objective-C side: the object ScreenCaptureKit talks to
// ---------------------------------------------------------------------------------------------------

/// Stream output and stream delegate of one capture session.
API_AVAILABLE(macos(12.3))
@interface CyRTCScreenStreamHandler : NSObject <SCStreamOutput, SCStreamDelegate>
- (instancetype)initWithSink:(std::shared_ptr<cyrtc::detail::AppleCaptureSink>)sink
                       queue:(dispatch_queue_t)queue;
@end

@implementation CyRTCScreenStreamHandler {
    std::shared_ptr<cyrtc::detail::AppleCaptureSink> _sink;
    dispatch_queue_t _queue;
}

- (instancetype)initWithSink:(std::shared_ptr<cyrtc::detail::AppleCaptureSink>)sink
                       queue:(dispatch_queue_t)queue {
    self = [super init];
    if (self != nil) {
        _sink = std::move(sink);
        _queue = queue;
    }
    return self;
}

// SCStreamOutput. Runs on the serial queue given to addStreamOutput:.
- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
                   ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen || sampleBuffer == NULL || !CMSampleBufferIsValid(sampleBuffer)) {
        return;
    }
    const cyrtc::TimePoint arrival = cyrtc::Clock::now();

    @autoreleasepool {
        // ScreenCaptureKit also emits samples that carry no new picture (idle: nothing changed on
        // screen; blank; suspended; started; stopped). Only a complete frame has pixels worth sending.
        CFArrayRef attachmentsArray = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
        if (attachmentsArray == NULL || CFArrayGetCount(attachmentsArray) == 0) {
            return;
        }
        NSDictionary *attachments = (__bridge NSDictionary *)CFArrayGetValueAtIndex(attachmentsArray, 0);
        id statusValue = attachments[SCStreamFrameInfoStatus];
        if (![statusValue isKindOfClass:[NSNumber class]]) {
            return;
        }
        const SCFrameStatus status = static_cast<SCFrameStatus>([(NSNumber *)statusValue integerValue]);
        if (status != SCFrameStatusComplete) {
            return;
        }

        CVImageBufferRef imageBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
        if (imageBuffer == NULL) {
            return;
        }
        if (CVPixelBufferGetPixelFormatType(imageBuffer) != kCVPixelFormatType_32BGRA) {
            // The stream was configured for BGRA; anything else cannot be described to the pipeline.
            _sink->deliverError(cyrtc::RtcError::CaptureFailure);
            return;
        }
        if (CVPixelBufferLockBaseAddress(imageBuffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
            return;
        }

        cyrtc::VideoFrameView frame;
        frame.format = cyrtc::PixelFormat::BGRA;
        frame.width = static_cast<int>(CVPixelBufferGetWidth(imageBuffer));
        frame.height = static_cast<int>(CVPixelBufferGetHeight(imageBuffer));
        frame.planes[0].data = static_cast<const std::uint8_t *>(CVPixelBufferGetBaseAddress(imageBuffer));
        // Rows are padded: the stride is the bytes-per-row of the buffer, not width * 4.
        frame.planes[0].stride = static_cast<int>(CVPixelBufferGetBytesPerRow(imageBuffer));
        frame.captureTime = arrival;
        if (frame.isValid()) {
            _sink->deliverFrame(frame);
        }

        // The view is only valid during the callback, which has returned: the pixels can go back.
        CVPixelBufferUnlockBaseAddress(imageBuffer, kCVPixelBufferLock_ReadOnly);
    }
}

// SCStreamDelegate. The stream stopped by itself: the window was closed, the display was unplugged, the
// user revoked the permission or stopped the sharing from the system UI.
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    (void)error;
    // Not called on the sample queue: hop onto it so that onError never overlaps onFrame.
    const std::shared_ptr<cyrtc::detail::AppleCaptureSink> sink = _sink;
    dispatch_async(_queue, ^{
        sink->deliverError(cyrtc::RtcError::CaptureFailure);
    });
}

@end

// ---------------------------------------------------------------------------------------------------
// C++ side
// ---------------------------------------------------------------------------------------------------

namespace cyrtc::detail {
namespace {

constexpr std::int64_t kNanosPerSecond = 1'000'000'000;

// Every wait on the system is bounded: a capture daemon that does not answer must not hang the caller.
constexpr std::int64_t kEnumerationTimeout = 3 * kNanosPerSecond;
constexpr std::int64_t kShareableContentTimeout = 5 * kNanosPerSecond;
constexpr std::int64_t kStartTimeout = 10 * kNanosPerSecond;
constexpr std::int64_t kStopTimeout = 3 * kNanosPerSecond;

/// Surfaces ScreenCaptureKit keeps for the frames the application has not released yet. Frames are
/// consumed inside the callback, so a short queue is enough.
///
/// NOTE(unverified): 3 is believed to be the default of the framework and the smallest value it accepts
/// (the documented upper bound is 8). If the stream fails to start with this value, try 5.
constexpr NSInteger kQueueDepth = 3;

constexpr std::uint32_t kMaxDisplays = 32;

constexpr std::string_view kDisplayPrefix = "display:";
constexpr std::string_view kWindowPrefix = "window:";

[[nodiscard]] dispatch_time_t deadlineIn(std::int64_t nanoseconds) noexcept {
    return dispatch_time(DISPATCH_TIME_NOW, nanoseconds);
}

[[nodiscard]] std::string toUtf8(NSString *string) {
    const char *utf8 = string != nil ? string.UTF8String : nullptr;
    return utf8 != nullptr ? std::string(utf8) : std::string();
}

/// Parses "<prefix><decimal number>", with nothing before or after.
[[nodiscard]] bool parseTargetId(std::string_view identifier, std::string_view prefix,
                                 std::uint32_t &value) noexcept {
    if (identifier.size() <= prefix.size() || identifier.substr(0, prefix.size()) != prefix) {
        return false;
    }
    const char *first = identifier.data() + prefix.size();
    const char *last = identifier.data() + identifier.size();
    const std::from_chars_result parsed = std::from_chars(first, last, value);
    return parsed.ec == std::errc{} && parsed.ptr == last;
}

// ---------------------------------------------------------------------------------------------------
// Geometry. ScreenCaptureKit describes displays and windows in points; frames are in pixels.
// ---------------------------------------------------------------------------------------------------

/// Pixels per point of a display (2 on a Retina display in its default mode). Core Graphics rather than
/// NSScreen.backingScaleFactor: it is callable from any thread and needs no AppKit.
[[nodiscard]] double displayPixelScale(CGDirectDisplayID displayId) noexcept {
    double scale = 1.0;
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displayId);
    if (mode != NULL) {
        const std::size_t points = CGDisplayModeGetWidth(mode);
        const std::size_t pixels = CGDisplayModeGetPixelWidth(mode);
        if (points > 0 && pixels > 0) {
            scale = static_cast<double>(pixels) / static_cast<double>(points);
        }
        CGDisplayModeRelease(mode);
    }
    return scale;
}

/// Pixels per point of the display under the centre of `frame` (global display coordinates).
[[nodiscard]] double pixelScaleAt(CGRect frame) noexcept {
    CGDirectDisplayID displayId = CGMainDisplayID();
    CGDirectDisplayID found = 0;
    std::uint32_t count = 0;
    const CGPoint centre = CGPointMake(CGRectGetMidX(frame), CGRectGetMidY(frame));
    if (CGGetDisplaysWithPoint(centre, 1, &found, &count) == kCGErrorSuccess && count > 0) {
        displayId = found;
    }
    return displayPixelScale(displayId);
}

[[nodiscard]] bool isActiveDisplay(CGDirectDisplayID displayId) noexcept {
    CGDirectDisplayID active[kMaxDisplays] = {};
    std::uint32_t count = 0;
    if (CGGetActiveDisplayList(kMaxDisplays, active, &count) != kCGErrorSuccess) {
        return false;
    }
    count = std::min(count, kMaxDisplays);
    return std::find(active, active + count, displayId) != active + count;
}

/// ScreenCaptureKit gives displays no name. "Display 1" is the main display: Core Graphics lists it
/// first.
[[nodiscard]] std::string displayName(CGDirectDisplayID displayId) {
    if (CGDisplayIsBuiltin(displayId) != 0) {
        return "Built-in Display";
    }
    CGDirectDisplayID active[kMaxDisplays] = {};
    std::uint32_t count = 0;
    if (CGGetActiveDisplayList(kMaxDisplays, active, &count) == kCGErrorSuccess) {
        count = std::min(count, kMaxDisplays);
        for (std::uint32_t index = 0; index < count; ++index) {
            if (active[index] == displayId) {
                return "Display " + std::to_string(index + 1);
            }
        }
    }
    return "Display " + std::to_string(displayId);
}

[[nodiscard]] std::string windowName(const std::string &application, const std::string &title) {
    if (application.empty() || application == title) {
        return title;
    }
    if (title.empty()) {
        return application;
    }
    return application + " - " + title;
}

/// Looks a window up without ScreenCaptureKit, so that creating a source neither waits on the capture
/// daemon nor raises the screen recording prompt. The owner name is always readable; the title only
/// once the permission is granted.
///
/// NOTE(unverified): CGWindowListCopyWindowInfo is believed not to be deprecated (only the
/// CGWindowListCreateImage family is, since macOS 14). If a recent SDK warns here, silence the warning
/// locally: there is no replacement that works without the permission.
[[nodiscard]] bool describeWindow(CGWindowID windowId, std::string &name) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, windowId);
    if (list == NULL) {
        return false;
    }
    NSArray *windows = CFBridgingRelease(list);
    id first = windows.firstObject;
    if (![first isKindOfClass:[NSDictionary class]]) {
        return false;
    }
    NSDictionary *info = first;
    id owner = info[(__bridge NSString *)kCGWindowOwnerName];
    id title = info[(__bridge NSString *)kCGWindowName];
    name = windowName([owner isKindOfClass:[NSString class]] ? toUtf8(owner) : std::string(),
                      [title isKindOfClass:[NSString class]] ? toUtf8(title) : std::string());
    if (name.empty()) {
        name = "Window " + std::to_string(windowId);
    }
    return true;
}

struct OutputSize {
    std::size_t width{0};
    std::size_t height{0};
};

/// The size of the frames to ask for: the native size, scaled down to fit the request while keeping the
/// aspect ratio. Never scaled up: the pipeline scales, and enlarging here would only cost bandwidth.
[[nodiscard]] OutputSize fitOutputSize(double nativeWidth, double nativeHeight, int requestedWidth,
                                       int requestedHeight) noexcept {
    nativeWidth = std::max(nativeWidth, 2.0);
    nativeHeight = std::max(nativeHeight, 2.0);
    double scale = 1.0;
    if (requestedWidth > 0 && requestedHeight > 0) {
        scale = std::min(static_cast<double>(requestedWidth) / nativeWidth,
                         static_cast<double>(requestedHeight) / nativeHeight);
    } else if (requestedWidth > 0) {
        scale = static_cast<double>(requestedWidth) / nativeWidth;
    } else if (requestedHeight > 0) {
        scale = static_cast<double>(requestedHeight) / nativeHeight;
    }
    scale = std::min(scale, 1.0);
    OutputSize size;
    size.width = static_cast<std::size_t>(std::max(std::lround(nativeWidth * scale), 2L));
    size.height = static_cast<std::size_t>(std::max(std::lround(nativeHeight * scale), 2L));
    return size;
}

// ---------------------------------------------------------------------------------------------------
// Asynchronous requests, made synchronous with a bounded wait
// ---------------------------------------------------------------------------------------------------

/// Outcome of an asynchronous request. It is shared between the waiting thread and the completion
/// handler, so a handler that runs after the wait timed out still writes into live memory.
struct CompletionOutcome {
    std::mutex mutex;
    bool completed{false};
    NSError *error{nil};
};

struct API_AVAILABLE(macos(12.3)) ShareableContentOutcome {
    std::mutex mutex;
    SCShareableContent *content{nil};
    NSError *error{nil};
};

/// What the system lets this process capture. `content` is nil on failure; `error` is then the reason,
/// or nil when the system did not answer in time.
struct API_AVAILABLE(macos(12.3)) ShareableContent {
    SCShareableContent *content{nil};
    NSError *error{nil};
};

/// Asks for the on-screen windows and the displays. Fails with SCStreamErrorUserDeclined while the
/// application has no screen recording permission; the first such call makes macOS show its prompt.
///
/// NOTE(unverified): the wait assumes the completion handler runs on a queue of the framework, never on
/// the calling thread or the main queue. If that were wrong, a call from the main thread would not
/// deadlock but would always run into the timeout.
API_AVAILABLE(macos(12.3))
ShareableContent fetchShareableContent(std::int64_t timeout) {
    const std::shared_ptr<ShareableContentOutcome> outcome = std::make_shared<ShareableContentOutcome>();
    dispatch_semaphore_t answered = dispatch_semaphore_create(0);
    [SCShareableContent
        getShareableContentExcludingDesktopWindows:YES
                               onScreenWindowsOnly:YES
                                 completionHandler:^(SCShareableContent *shareableContent, NSError *error) {
                                     {
                                         const std::lock_guard<std::mutex> lock(outcome->mutex);
                                         outcome->content = shareableContent;
                                         outcome->error = error;
                                     }
                                     dispatch_semaphore_signal(answered);
                                 }];

    ShareableContent result;
    if (dispatch_semaphore_wait(answered, deadlineIn(timeout)) != 0) {
        return result;
    }
    const std::lock_guard<std::mutex> lock(outcome->mutex);
    result.content = outcome->content;
    result.error = outcome->error;
    return result;
}

/// A refusal of the system (screen recording permission, entitlements) is NotSupported; everything else,
/// including a request that timed out (nil), is CaptureFailure.
///
/// NOTE(unverified): SCStreamErrorUserDeclined (-3801) is the code expected for a missing screen
/// recording permission, from SCShareableContent as well as from startCapture. Check on a Mac with the
/// permission revoked that start() does return NotSupported.
API_AVAILABLE(macos(12.3))
RtcError mapStreamError(NSError *error) {
    if (error != nil && [error.domain isEqualToString:SCStreamErrorDomain] &&
        (error.code == SCStreamErrorUserDeclined || error.code == SCStreamErrorMissingEntitlements)) {
        return RtcError::NotSupported;
    }
    return RtcError::CaptureFailure;
}

// ---------------------------------------------------------------------------------------------------
// Lookup and enumeration
// ---------------------------------------------------------------------------------------------------

API_AVAILABLE(macos(12.3))
SCDisplay *findDisplay(SCShareableContent *content, CGDirectDisplayID displayId) {
    for (SCDisplay *display in content.displays) {
        if (display.displayID == displayId) {
            return display;
        }
    }
    return nil;
}

API_AVAILABLE(macos(12.3))
SCWindow *findWindow(SCShareableContent *content, CGWindowID windowId) {
    for (SCWindow *window in content.windows) {
        if (window.windowID == windowId) {
            return window;
        }
    }
    return nil;
}

/// A window worth offering in a picker: a normal (layer 0), titled, visible window of another
/// application. That leaves out the menu bar, the Dock, overlays, and the windows of this process.
API_AVAILABLE(macos(12.3))
bool isPickableWindow(SCWindow *window) {
    if (![window isOnScreen] || window.windowLayer != 0 || window.title.length == 0) {
        return false;
    }
    SCRunningApplication *owner = window.owningApplication;
    return owner != nil && owner.processID != getpid();
}

/// Pixels per point of a window. macOS 14 reports it on the content filter; before that it is the scale
/// of the display the window is on.
///
/// NOTE(unverified): SCContentFilter.pointPixelScale (float, macOS 14.0) is only compiled with an SDK
/// that has it.
API_AVAILABLE(macos(12.3))
double windowPixelScale(SCContentFilter *filter, CGRect frame) {
#    if defined(__MAC_14_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_14_0
    if (@available(macOS 14.0, *)) {
        const double scale = static_cast<double>(filter.pointPixelScale);
        if (scale > 0.0) {
            return scale;
        }
    }
#    else
    (void)filter;
#    endif
    return pixelScaleAt(frame);
}

API_AVAILABLE(macos(12.3))
void appendTargets(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices) {
    const ShareableContent shareable = fetchShareableContent(kEnumerationTimeout);
    if (shareable.content == nil) {
        return;
    }

    // Collected apart, so that `devices` stays untouched if anything fails half-way.
    std::vector<CaptureDeviceInfo> found;
    if (kind == CaptureKind::Screen) {
        const CGDirectDisplayID mainDisplay = CGMainDisplayID();
        for (SCDisplay *display in shareable.content.displays) {
            const CGDirectDisplayID displayId = display.displayID;
            const double scale = displayPixelScale(displayId);
            CaptureDeviceInfo info;
            info.id = std::string(kDisplayPrefix) + std::to_string(displayId);
            info.name = displayName(displayId);
            info.kind = CaptureKind::Screen;
            info.isDefault = displayId == mainDisplay;
            info.width = static_cast<int>(std::lround(static_cast<double>(display.width) * scale));
            info.height = static_cast<int>(std::lround(static_cast<double>(display.height) * scale));
            found.push_back(std::move(info));
        }
    } else {
        for (SCWindow *window in shareable.content.windows) {
            if (!isPickableWindow(window)) {
                continue;
            }
            const CGRect frame = window.frame;
            const double scale = pixelScaleAt(frame);
            CaptureDeviceInfo info;
            info.id = std::string(kWindowPrefix) + std::to_string(window.windowID);
            info.name = windowName(toUtf8(window.owningApplication.applicationName), toUtf8(window.title));
            info.kind = CaptureKind::Window;
            info.isDefault = false;
            info.width = static_cast<int>(std::lround(static_cast<double>(frame.size.width) * scale));
            info.height = static_cast<int>(std::lround(static_cast<double>(frame.size.height) * scale));
            found.push_back(std::move(info));
        }
    }
    devices.insert(devices.end(), std::make_move_iterator(found.begin()),
                   std::make_move_iterator(found.end()));
}

// ---------------------------------------------------------------------------------------------------
// The source
// ---------------------------------------------------------------------------------------------------

/// What a source captures. Resolved against the shareable content each time the source starts.
struct ScreenTarget {
    CaptureKind kind{CaptureKind::Screen};
    bool usePrimaryDisplay{false}; ///< Screen only: whichever display is the main one at start().
    std::uint32_t nativeId{0};     ///< CGDirectDisplayID or CGWindowID.
};

class API_AVAILABLE(macos(12.3)) ScreenCaptureKitSource final : public IVideoCaptureSource {
public:
    ScreenCaptureKitSource(const ScreenTarget &target, bool captureCursor, std::string name)
        : target_(target), captureCursor_(captureCursor), name_(std::move(name)),
          queue_(dispatch_queue_create(
              "cyrtc.capture.screen",
              dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0))) {}

    ~ScreenCaptureKitSource() override { stop(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return target_.kind; }
    [[nodiscard]] std::string name() const override { return name_; }
    [[nodiscard]] bool isRunning() const noexcept override { return sinkSlot_.isArmed(); }

    Status start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) override {
        if (!callbacks.onFrame) {
            return RtcError::InvalidArgument;
        }
        if (sinkSlot_.isArmed()) {
            return RtcError::InvalidState;
        }
        Status status = RtcError::InternalError;
        try {
            @autoreleasepool {
                @try {
                    // Releases a session that stopped by itself (onError) and was never stop()ped.
                    teardown();
                    status = startCapture(format, callbacks);
                } @catch (NSException *exception) {
                    (void)exception;
                    status = RtcError::CaptureFailure;
                }
            }
        } catch (const std::bad_alloc &) {
            status = RtcError::OutOfMemory;
        } catch (...) {
            status = RtcError::InternalError;
        }
        if (!status) {
            stop(); // Releases whatever startCapture() had set up before it failed.
        }
        return status;
    }

    void stop() override {
        try {
            @autoreleasepool {
                @try {
                    teardown();
                } @catch (NSException *exception) {
                    (void)exception;
                }
            }
        } catch (...) {
        }
    }

private:
    /// Builds and starts the stream. On failure it returns the error and leaves the members as they
    /// are: start() calls stop(), which releases them.
    Status startCapture(const VideoCaptureFormat &request, VideoCaptureCallbacks &callbacks) {
        const ShareableContent shareable = fetchShareableContent(kShareableContentTimeout);
        if (shareable.content == nil) {
            return mapStreamError(shareable.error);
        }

        SCContentFilter *filter = nil;
        double nativeWidth = 0.0;
        double nativeHeight = 0.0;
        if (target_.kind == CaptureKind::Window) {
            SCWindow *window = findWindow(shareable.content, target_.nativeId);
            if (window == nil) {
                return RtcError::CaptureFailure; // Closed, or minimized off screen, since it was chosen.
            }
            // The window alone, whatever covers it and whichever display it is on.
            filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
            // NOTE(unverified): the frame of the window, in points, times the scale of its display is
            // taken as the native size of the capture. Check that a window is delivered unscaled.
            const CGRect frame = window.frame;
            const double scale = windowPixelScale(filter, frame);
            nativeWidth = static_cast<double>(frame.size.width) * scale;
            nativeHeight = static_cast<double>(frame.size.height) * scale;
        } else {
            SCDisplay *display = nil;
            if (target_.usePrimaryDisplay) {
                display = findDisplay(shareable.content, CGMainDisplayID());
                if (display == nil) {
                    display = shareable.content.displays.firstObject;
                }
            } else {
                display = findDisplay(shareable.content, target_.nativeId);
            }
            if (display == nil) {
                return RtcError::CaptureFailure; // Unplugged since it was chosen.
            }
            filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
            const double scale = displayPixelScale(display.displayID);
            nativeWidth = static_cast<double>(display.width) * scale;
            nativeHeight = static_cast<double>(display.height) * scale;
        }
        if (filter == nil) {
            return RtcError::CaptureFailure;
        }

        const OutputSize size = fitOutputSize(nativeWidth, nativeHeight, request.width, request.height);
        const double frameRate = sanitizeFrameRate(request.framesPerSecond);

        SCStreamConfiguration *configuration = [[SCStreamConfiguration alloc] init];
        configuration.width = size.width;
        configuration.height = size.height;
        // Milli-frames per second keep rates such as 29.97 exact enough.
        configuration.minimumFrameInterval =
            CMTimeMake(1000, static_cast<std::int32_t>(std::lround(frameRate * 1000.0)));
        configuration.pixelFormat = kCVPixelFormatType_32BGRA;
        configuration.showsCursor = captureCursor_ ? YES : NO;
        // The output size is fixed for the life of the stream: a window that grows afterwards is scaled
        // into it rather than cropped.
        // NOTE(unverified): behaviour of scalesToFit when the captured window is resized.
        configuration.scalesToFit = YES;
        configuration.queueDepth = kQueueDepth;

        const std::shared_ptr<AppleCaptureSink> sink =
            std::make_shared<AppleCaptureSink>(std::move(callbacks));
        CyRTCScreenStreamHandler *handler = [[CyRTCScreenStreamHandler alloc] initWithSink:sink queue:queue_];
        SCStream *stream = [[SCStream alloc] initWithFilter:filter
                                              configuration:configuration
                                                   delegate:handler];
        if (handler == nil || stream == nil) {
            (void)sink->disarm();
            return RtcError::CaptureFailure;
        }

        // From here on stop() knows the session and can undo it.
        sinkSlot_.set(sink);
        handler_ = handler;
        stream_ = stream;

        NSError *outputError = nil;
        if (![stream addStreamOutput:handler
                                type:SCStreamOutputTypeScreen
                  sampleHandlerQueue:queue_
                               error:&outputError]) {
            return RtcError::CaptureFailure;
        }

        streamStartRequested_ = true;
        const std::shared_ptr<CompletionOutcome> outcome = std::make_shared<CompletionOutcome>();
        dispatch_semaphore_t finished = dispatch_semaphore_create(0);
        [stream startCaptureWithCompletionHandler:^(NSError *startError) {
            {
                const std::lock_guard<std::mutex> lock(outcome->mutex);
                outcome->completed = true;
                outcome->error = startError;
            }
            dispatch_semaphore_signal(finished);
        }];
        (void)dispatch_semaphore_wait(finished, deadlineIn(kStartTimeout));

        bool completed = false;
        NSError *startFailure = nil;
        {
            const std::lock_guard<std::mutex> lock(outcome->mutex);
            completed = outcome->completed;
            startFailure = outcome->error;
        }
        if (!completed) {
            // No answer in time. The stream may still come up later: stop() asks it to stop.
            return RtcError::CaptureFailure;
        }
        if (startFailure != nil) {
            streamStartRequested_ = false; // It never started: there is nothing to stop.
            return mapStreamError(startFailure);
        }
        return {};
    }

    /// Ends the current session, if any. Safe in every state, including a half-built session.
    void teardown() {
        const std::shared_ptr<AppleCaptureSink> sink = sinkSlot_.take();
        // Kept alive to the end of the function: ARC may otherwise release a local after its last use,
        // and the framework is not known to retain its output and delegate.
        NS_VALID_UNTIL_END_OF_SCOPE SCStream *stream = stream_;
        NS_VALID_UNTIL_END_OF_SCOPE CyRTCScreenStreamHandler *handler = handler_;
        const bool startRequested = streamStartRequested_;
        stream_ = nil;
        handler_ = nil;
        streamStartRequested_ = false;
        if (sink == nullptr) {
            return;
        }

        // A stream that reported didStopWithError is already stopped: stopping it again only fails.
        const bool stoppedByItself = sink->hasFailed();

        // First the guarantee of stop(): wait for a running callback, forbid any other.
        const bool canWait = sink->disarm();

        if (stream != nil && startRequested && !stoppedByItself) {
            dispatch_semaphore_t stopped = dispatch_semaphore_create(0);
            [stream stopCaptureWithCompletionHandler:^(NSError *stopError) {
                (void)stopError;
                // Captured on purpose: the stream and its handler live until the stop has completed,
                // even when the wait below gives up or is skipped.
                (void)stream;
                (void)handler;
                dispatch_semaphore_signal(stopped);
            }];
            if (canWait) {
                (void)dispatch_semaphore_wait(stopped, deadlineIn(kStopTimeout));
            }
        }

        if (canWait) {
            // Drains the sample queue: the blocks already queued run (and find the sink disarmed) before
            // stop() returns. Skipped when stop() was called from a callback, that is from this very
            // queue: dispatch_sync would deadlock.
            dispatch_sync(queue_, ^{
            });
        }
    }

    const ScreenTarget target_;
    const bool captureCursor_;
    const std::string name_;
    const dispatch_queue_t queue_;

    AppleCaptureSinkSlot sinkSlot_;
    SCStream *stream_{nil};
    CyRTCScreenStreamHandler *handler_{nil};
    bool streamStartRequested_{false};
};

API_AVAILABLE(macos(12.3))
Result<std::shared_ptr<IVideoCaptureSource>> makeSource(const ScreenCaptureOptions &options) {
    ScreenTarget target;
    std::string name;
    if (options.kind == CaptureKind::Screen) {
        target.kind = CaptureKind::Screen;
        if (options.id.empty()) {
            target.usePrimaryDisplay = true;
            name = displayName(CGMainDisplayID());
        } else {
            if (!parseTargetId(options.id, kDisplayPrefix, target.nativeId) ||
                !isActiveDisplay(target.nativeId)) {
                return RtcError::InvalidArgument;
            }
            name = displayName(target.nativeId);
        }
    } else if (options.kind == CaptureKind::Window) {
        target.kind = CaptureKind::Window;
        if (!parseTargetId(options.id, kWindowPrefix, target.nativeId) ||
            !describeWindow(target.nativeId, name)) {
            return RtcError::InvalidArgument;
        }
    } else {
        return RtcError::InvalidArgument;
    }
    return std::make_shared<ScreenCaptureKitSource>(target, options.captureCursor, std::move(name));
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry points: the only places that check the OS version
// ---------------------------------------------------------------------------------------------------

bool screenCaptureKitAvailable() noexcept {
    if (@available(macOS 12.3, *)) {
        return true;
    }
    return false;
}

void enumerateScreenCaptureKitTargets(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices) {
    if (kind != CaptureKind::Screen && kind != CaptureKind::Window) {
        return;
    }
    if (@available(macOS 12.3, *)) {
        try {
            @autoreleasepool {
                @try {
                    appendTargets(kind, devices);
                } @catch (NSException *exception) {
                    (void)exception;
                }
            }
        } catch (...) {
        }
    }
}

Result<std::shared_ptr<IVideoCaptureSource>>
createScreenCaptureKitSource(const ScreenCaptureOptions &options) {
    Result<std::shared_ptr<IVideoCaptureSource>> result = RtcError::NotSupported;
    if (@available(macOS 12.3, *)) {
        try {
            @autoreleasepool {
                @try {
                    result = makeSource(options);
                } @catch (NSException *exception) {
                    (void)exception;
                    result = RtcError::CaptureFailure;
                }
            }
        } catch (const std::bad_alloc &) {
            result = RtcError::OutOfMemory;
        } catch (...) {
            result = RtcError::InternalError;
        }
    }
    return result;
}

} // namespace cyrtc::detail

#elif TARGET_OS_OSX

// Built with an SDK older than macOS 12.3: there is no ScreenCaptureKit to compile against.

namespace cyrtc::detail {

bool screenCaptureKitAvailable() noexcept {
    return false;
}

void enumerateScreenCaptureKitTargets(CaptureKind kind, std::vector<CaptureDeviceInfo> &devices) {
    (void)kind;
    (void)devices;
}

Result<std::shared_ptr<IVideoCaptureSource>>
createScreenCaptureKitSource(const ScreenCaptureOptions &options) {
    (void)options;
    return RtcError::NotSupported;
}

} // namespace cyrtc::detail

#endif // CYRTC_HAS_SCREENCAPTUREKIT
