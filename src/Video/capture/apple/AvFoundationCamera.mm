/// @file AvFoundationCamera.mm
/// Camera capture with AVFoundation, on macOS and iOS.
///
/// Threading. Every source owns one serial dispatch queue. AVCaptureVideoDataOutput delivers the samples
/// on it, and the session notifications (runtime error, device unplugged), which are posted on threads
/// of the framework, are re-posted to it: onFrame and onError therefore never overlap, and never run on
/// the thread that calls start() or stop(). The delegate object does not know the C++ source; it only
/// holds the AppleCaptureSink of its session (see AppleCaptureSink.hpp).
///
/// Frames are delivered as NV12, straight from the planes of the CVPixelBuffer, in the orientation of
/// the sensor: no rotation is applied or reported (see the note in the sample callback).
///
/// Compile with ARC (-fobjc-arc).

#include "AvFoundationCamera.hpp"

#include "AppleCaptureSink.hpp"

#include <TargetConditionals.h>

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#if !__has_feature(objc_arc)
#    error "AvFoundationCamera.mm must be compiled with ARC (-fobjc-arc)"
#endif

// AVCaptureDeviceTypeExternal and AVCaptureDeviceTypeContinuityCamera exist from the macOS 14 and
// iOS 17 SDKs on. Older SDKs only know AVCaptureDeviceTypeExternalUnknown (macOS).
#if TARGET_OS_OSX
#    if defined(__MAC_14_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_14_0
#        define CYRTC_SDK_HAS_EXTERNAL_CAMERA_TYPE 1
#    endif
#elif TARGET_OS_IOS
#    if defined(__IPHONE_17_0) && __IPHONE_OS_VERSION_MAX_ALLOWED >= __IPHONE_17_0
#        define CYRTC_SDK_HAS_EXTERNAL_CAMERA_TYPE 1
#    endif
#endif
#ifndef CYRTC_SDK_HAS_EXTERNAL_CAMERA_TYPE
#    define CYRTC_SDK_HAS_EXTERNAL_CAMERA_TYPE 0
#endif

// ---------------------------------------------------------------------------------------------------
// Objective-C side: the object AVFoundation talks to
// ---------------------------------------------------------------------------------------------------

/// Sample-buffer delegate of one capture session.
@interface CyRTCCameraFrameHandler : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
- (instancetype)initWithSink:(std::shared_ptr<cyrtc::detail::AppleCaptureSink>)sink;
@end

@implementation CyRTCCameraFrameHandler {
    std::shared_ptr<cyrtc::detail::AppleCaptureSink> _sink;
}

- (instancetype)initWithSink:(std::shared_ptr<cyrtc::detail::AppleCaptureSink>)sink {
    self = [super init];
    if (self != nil) {
        _sink = std::move(sink);
    }
    return self;
}

// Runs on the serial queue given to setSampleBufferDelegate:queue:.
- (void)captureOutput:(AVCaptureOutput *)output
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
           fromConnection:(AVCaptureConnection *)connection {
    (void)output;
    (void)connection;
    if (sampleBuffer == NULL) {
        return;
    }
    const cyrtc::TimePoint arrival = cyrtc::Clock::now();

    @autoreleasepool {
        CVImageBufferRef imageBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
        if (imageBuffer == NULL) {
            return;
        }

        // The output was asked for bi-planar 4:2:0. Video range is the request; full range is accepted
        // as a fallback for the rare device that offers nothing else. Both have the NV12 layout, and a
        // VideoFrameView has no field for the range.
        const OSType pixelFormat = CVPixelBufferGetPixelFormatType(imageBuffer);
        const bool biPlanar420 = pixelFormat == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
                                 pixelFormat == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
        if (!biPlanar420 || CVPixelBufferGetPlaneCount(imageBuffer) < 2) {
            _sink->deliverError(cyrtc::RtcError::CaptureFailure);
            return;
        }
        if (CVPixelBufferLockBaseAddress(imageBuffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
            return;
        }

        cyrtc::VideoFrameView frame;
        frame.format = cyrtc::PixelFormat::NV12;
        frame.width = static_cast<int>(CVPixelBufferGetWidth(imageBuffer));
        frame.height = static_cast<int>(CVPixelBufferGetHeight(imageBuffer));
        for (std::size_t plane = 0; plane < 2; ++plane) {
            // Rows are padded: each plane has its own bytes-per-row.
            frame.planes[plane].data =
                static_cast<const std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(imageBuffer, plane));
            frame.planes[plane].stride =
                static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(imageBuffer, plane));
        }
        frame.captureTime = arrival;
        // Limitation: on iOS the buffer is in the orientation of the sensor (landscape), whatever way
        // the device is held. Reporting VideoRotation would need the interface orientation, which only
        // UIKit knows, on the main thread: the frames are delivered unrotated, with rotation None.
        if (frame.isValid()) {
            _sink->deliverFrame(frame);
        }

        // The view is only valid during the callback, which has returned: the pixels can go back.
        CVPixelBufferUnlockBaseAddress(imageBuffer, kCVPixelBufferLock_ReadOnly);
    }
}

@end

// ---------------------------------------------------------------------------------------------------
// C++ side
// ---------------------------------------------------------------------------------------------------

namespace cyrtc::detail {
namespace {

constexpr std::int64_t kNanosPerSecond = 1'000'000'000;

/// How long start() waits for the user to answer the camera permission prompt.
constexpr std::int64_t kAuthorizationTimeout = 60 * kNanosPerSecond;

constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 720;

/// Cameras publish rates such as 29.97 or 30.00003 for "30": a format supports a rate when one of its
/// ranges comes this close to it.
constexpr double kFrameRateTolerance = 0.5;

[[nodiscard]] std::string toUtf8(NSString *string) {
    const char *utf8 = string != nil ? string.UTF8String : nullptr;
    return utf8 != nullptr ? std::string(utf8) : std::string();
}

// ---------------------------------------------------------------------------------------------------
// Devices
// ---------------------------------------------------------------------------------------------------

/// The device types the enumeration asks for: built-in cameras (front and back on iOS) and external
/// ones (USB, Continuity Camera).
[[nodiscard]] NSArray<AVCaptureDeviceType> *cameraDeviceTypes() {
    NSMutableArray<AVCaptureDeviceType> *types =
        [NSMutableArray arrayWithObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
#if CYRTC_SDK_HAS_EXTERNAL_CAMERA_TYPE
    // NOTE(unverified): both constants are believed to be introduced by macOS 14.0 and iOS 17.0.
    if (@available(macOS 14.0, iOS 17.0, *)) {
        [types addObject:AVCaptureDeviceTypeExternal];
        [types addObject:AVCaptureDeviceTypeContinuityCamera];
        return types;
    }
#endif
#if TARGET_OS_OSX
    // The only name of external cameras before macOS 14; deprecated since.
#    pragma clang diagnostic push
#    pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [types addObject:AVCaptureDeviceTypeExternalUnknown];
#    pragma clang diagnostic pop
#endif
    return types;
}

[[nodiscard]] NSArray<AVCaptureDevice *> *discoverCameras() {
    AVCaptureDeviceDiscoverySession *discovery =
        [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:cameraDeviceTypes()
                                                               mediaType:AVMediaTypeVideo
                                                                position:AVCaptureDevicePositionUnspecified];
    return discovery.devices;
}

/// The camera an id names, or the default camera for an empty id. nil when there is none.
[[nodiscard]] AVCaptureDevice *findCamera(const std::string &deviceId) {
    if (deviceId.empty()) {
        return [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
    }
    NSString *uniqueId = [NSString stringWithUTF8String:deviceId.c_str()];
    if (uniqueId == nil) {
        return nil; // Not valid UTF-8: no device has such an id.
    }
    AVCaptureDevice *device = [AVCaptureDevice deviceWithUniqueID:uniqueId];
    return (device != nil && [device hasMediaType:AVMediaTypeVideo]) ? device : nil;
}

// ---------------------------------------------------------------------------------------------------
// Authorization
// ---------------------------------------------------------------------------------------------------

/// True when the application may use the camera. Raises the system prompt the first time, and waits
/// for the answer for a bounded time: an unanswered prompt counts as a refusal for this start().
[[nodiscard]] bool ensureCameraAccess() {
    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo]) {
    case AVAuthorizationStatusAuthorized:
        return true;
    case AVAuthorizationStatusDenied:
    case AVAuthorizationStatusRestricted:
        return false;
    case AVAuthorizationStatusNotDetermined:
        break;
    }

    // Shared with the handler, which may run after the wait below gave up.
    const std::shared_ptr<std::atomic<bool>> granted = std::make_shared<std::atomic<bool>>(false);
    dispatch_semaphore_t answered = dispatch_semaphore_create(0);
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo
                             completionHandler:^(BOOL allowed) {
                                 granted->store(allowed != NO, std::memory_order_release);
                                 dispatch_semaphore_signal(answered);
                             }];
    if (dispatch_semaphore_wait(answered, dispatch_time(DISPATCH_TIME_NOW, kAuthorizationTimeout)) != 0) {
        return false;
    }
    return granted->load(std::memory_order_acquire);
}

// ---------------------------------------------------------------------------------------------------
// Format selection
// ---------------------------------------------------------------------------------------------------

struct FormatChoice {
    AVCaptureDeviceFormat *format{nil};
    AVFrameRateRange *range{nil}; ///< The range of `format` closest to the requested rate.
};

/// How well a device format answers a request. Lower is better, field by field in this order.
struct FormatRank {
    bool rateUnsupported{true}; ///< A format that cannot do the requested rate loses to any that can.
    long sizeDistance{0};       ///< |width - wanted| + |height - wanted|, in pixels.
    double rateGap{0.0};        ///< How far the closest range is from the rate, when unsupported.
    int subtypePenalty{0};      ///< Native NV12 avoids a conversion inside AVFoundation.
    double maxRate{0.0};        ///< Among equals, the slowest format: on iOS the high-speed formats
                                ///< trade image quality for their frame rate.

    [[nodiscard]] bool betterThan(const FormatRank &other) const noexcept {
        return std::tie(rateUnsupported, sizeDistance, rateGap, subtypePenalty, maxRate) <
               std::tie(other.rateUnsupported, other.sizeDistance, other.rateGap, other.subtypePenalty,
                        other.maxRate);
    }
};

/// The format of `device` closest to the requested size among those that support the requested rate,
/// or the closest overall when none does. A dimension of 0 is not compared.
[[nodiscard]] FormatChoice chooseFormat(AVCaptureDevice *device, int wantedWidth, int wantedHeight,
                                        double wantedRate) {
    FormatChoice best;
    FormatRank bestRank;
    for (AVCaptureDeviceFormat *candidate in device.formats) {
        CMFormatDescriptionRef description = candidate.formatDescription;
        if (description == NULL || CMFormatDescriptionGetMediaType(description) != kCMMediaType_Video) {
            continue;
        }

        AVFrameRateRange *closest = nil;
        double closestGap = 0.0;
        for (AVFrameRateRange *range in candidate.videoSupportedFrameRateRanges) {
            double gap = 0.0;
            if (wantedRate > range.maxFrameRate) {
                gap = wantedRate - range.maxFrameRate;
            } else if (wantedRate < range.minFrameRate) {
                gap = range.minFrameRate - wantedRate;
            }
            if (closest == nil || gap < closestGap) {
                closest = range;
                closestGap = gap;
            }
        }
        if (closest == nil) {
            continue;
        }

        const CMVideoDimensions size = CMVideoFormatDescriptionGetDimensions(description);
        const FourCharCode subtype = CMFormatDescriptionGetMediaSubType(description);

        FormatRank rank;
        rank.rateUnsupported = closestGap > kFrameRateTolerance;
        rank.rateGap = rank.rateUnsupported ? closestGap : 0.0;
        rank.sizeDistance = 0;
        if (wantedWidth > 0) {
            rank.sizeDistance += std::labs(static_cast<long>(size.width) - static_cast<long>(wantedWidth));
        }
        if (wantedHeight > 0) {
            rank.sizeDistance += std::labs(static_cast<long>(size.height) - static_cast<long>(wantedHeight));
        }
        if (subtype == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) {
            rank.subtypePenalty = 0;
        } else if (subtype == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange) {
            rank.subtypePenalty = 1;
        } else {
            rank.subtypePenalty = 2;
        }
        rank.maxRate = closest.maxFrameRate;

        if (best.format == nil || rank.betterThan(bestRank)) {
            best.format = candidate;
            best.range = closest;
            bestRank = rank;
        }
    }
    return best;
}

/// The frame duration to set for `rate` inside `range`.
///
/// Many cameras, USB ones on macOS in particular, publish each rate as a degenerate range with an odd
/// timescale (30.00003 fps), and AVFoundation raises an exception for a duration that is not exactly
/// inside a range. At either end of the range the duration is therefore the one the range publishes,
/// never one computed from the rate.
[[nodiscard]] CMTime frameDurationFor(AVFrameRateRange *range, double rate) {
    if (rate >= range.maxFrameRate - kFrameRateTolerance) {
        return range.minFrameDuration;
    }
    if (rate <= range.minFrameRate + kFrameRateTolerance) {
        return range.maxFrameDuration;
    }
    return CMTimeMake(1000, static_cast<std::int32_t>(std::lround(rate * 1000.0)));
}

/// Asks the output for NV12. Returns false when the device can produce neither range of it.
[[nodiscard]] bool selectOutputPixelFormat(AVCaptureVideoDataOutput *output) {
    OSType chosen = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    // The list can be empty until the output is connected: in that case the request is simply tried.
    NSArray<NSNumber *> *available = output.availableVideoCVPixelFormatTypes;
    NSNumber *videoRange = @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    NSNumber *fullRange = @(kCVPixelFormatType_420YpCbCr8BiPlanarFullRange);
    if (available.count > 0 && ![available containsObject:videoRange]) {
        if (![available containsObject:fullRange]) {
            return false;
        }
        chosen = kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
    }
    @try {
        // Raises NSInvalidArgumentException for a pixel format the output does not support.
        output.videoSettings = @{(__bridge NSString *)kCVPixelBufferPixelFormatTypeKey : @(chosen)};
    } @catch (NSException *exception) {
        (void)exception;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------
// The source
// ---------------------------------------------------------------------------------------------------

class AvFoundationCamera final : public IVideoCaptureSource {
public:
    AvFoundationCamera(std::string deviceId, std::string name)
        : deviceId_(std::move(deviceId)), name_(std::move(name)),
          queue_(dispatch_queue_create(
              "cyrtc.capture.camera",
              dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0))) {}

    ~AvFoundationCamera() override { stop(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return CaptureKind::Camera; }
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
    /// Builds and starts the session. On failure it returns the error and leaves the members as they
    /// are: start() calls stop(), which releases them.
    Status startCapture(const VideoCaptureFormat &request, VideoCaptureCallbacks &callbacks) {
        if (!ensureCameraAccess()) {
            return RtcError::NotSupported;
        }

        AVCaptureDevice *device = findCamera(deviceId_);
        if (device == nil) {
            return RtcError::CaptureFailure; // Unplugged since it was chosen, or no camera at all.
        }

        NSError *inputError = nil;
        AVCaptureDeviceInput *input = [AVCaptureDeviceInput deviceInputWithDevice:device error:&inputError];
        if (input == nil) {
            const bool refused = inputError != nil &&
                                 [inputError.domain isEqualToString:AVFoundationErrorDomain] &&
                                 inputError.code == AVErrorApplicationIsNotAuthorizedToUseDevice;
            return refused ? RtcError::NotSupported : RtcError::CaptureFailure;
        }

        AVCaptureSession *session = [[AVCaptureSession alloc] init];
        AVCaptureVideoDataOutput *output = [[AVCaptureVideoDataOutput alloc] init];
        const std::shared_ptr<AppleCaptureSink> sink =
            std::make_shared<AppleCaptureSink>(std::move(callbacks));
        CyRTCCameraFrameHandler *handler = [[CyRTCCameraFrameHandler alloc] initWithSink:sink];

        // The checks come first: addInput: and addOutput: raise an exception when they cannot comply.
        bool wired = false;
        [session beginConfiguration];
        if ([session canAddInput:input] && [session canAddOutput:output]) {
            [session addInput:input];
            [session addOutput:output];
            // A frame that arrives while onFrame is still running is dropped, as the interface says.
            output.alwaysDiscardsLateVideoFrames = YES;
            wired = selectOutputPixelFormat(output);
            [output setSampleBufferDelegate:handler queue:queue_];
        }
        [session commitConfiguration];
        if (!wired) {
            [output setSampleBufferDelegate:nil queue:nil];
            (void)sink->disarm();
            return RtcError::CaptureFailure;
        }

        // From here on stop() knows the session and can undo it.
        sinkSlot_.set(sink);
        session_ = session;
        output_ = output;
        handler_ = handler;

        // Both notifications are posted on a thread of AVFoundation: hop onto the sample queue so that
        // onError never overlaps onFrame. The blocks hold the sink of this session only, so a late
        // notification cannot reach a session started afterwards.
        dispatch_queue_t queue = queue_;
        void (^reportFailure)(NSNotification *) = ^(NSNotification *notification) {
            (void)notification;
            dispatch_async(queue, ^{
                sink->deliverError(RtcError::CaptureFailure);
            });
        };
        NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
        runtimeErrorObserver_ = [center addObserverForName:AVCaptureSessionRuntimeErrorNotification
                                                    object:session
                                                     queue:nil
                                                usingBlock:reportFailure];
        disconnectObserver_ = [center addObserverForName:AVCaptureDeviceWasDisconnectedNotification
                                                  object:device
                                                   queue:nil
                                              usingBlock:reportFailure];

        const bool anySize = request.width <= 0 && request.height <= 0;
        const int wantedWidth = anySize ? kDefaultWidth : request.width;
        const int wantedHeight = anySize ? kDefaultHeight : request.height;
        const double wantedRate = sanitizeFrameRate(request.framesPerSecond);
        const FormatChoice choice = chooseFormat(device, wantedWidth, wantedHeight, wantedRate);

        // The device stays locked across startRunning. On macOS a session that starts with an unlocked
        // device applies its own preset and discards the format chosen here; on iOS setting activeFormat
        // switches the session to the input-priority preset, and the lock is merely harmless.
        //
        // NOTE(unverified): this is the pattern the AVCaptureDevice documentation describes for macOS;
        // check on a Mac that the delivered frames have the size of the chosen format.
        NSError *lockError = nil;
        const bool locked = choice.format != nil && [device lockForConfiguration:&lockError];
        if (locked) {
            @try {
                device.activeFormat = choice.format;
                // Setting the format resets the frame durations: the rate comes second.
                device.activeVideoMinFrameDuration = frameDurationFor(choice.range, wantedRate);
            } @catch (NSException *exception) {
                // A duration the device rejects is not fatal: the camera runs at its default rate.
                (void)exception;
            }
        }
        // Without the lock (device held exclusively by another client) the session starts with the
        // format it picks itself: the size is a hint, and the pipeline scales.
        [session startRunning]; // Synchronous: returns once the session runs, or has failed to.
        if (locked) {
            [device unlockForConfiguration];
        }

        if (![session isRunning]) {
            return RtcError::CaptureFailure;
        }
        return {};
    }

    /// Ends the current session, if any. Safe in every state, including a half-built session.
    void teardown() {
        const std::shared_ptr<AppleCaptureSink> sink = sinkSlot_.take();
        // Kept alive to the end of the function (ARC may otherwise release a local after its last use):
        // the output is not known to retain its delegate.
        NS_VALID_UNTIL_END_OF_SCOPE AVCaptureSession *session = session_;
        NS_VALID_UNTIL_END_OF_SCOPE AVCaptureVideoDataOutput *output = output_;
        NS_VALID_UNTIL_END_OF_SCOPE CyRTCCameraFrameHandler *handler = handler_;
        id runtimeErrorObserver = runtimeErrorObserver_;
        id disconnectObserver = disconnectObserver_;
        session_ = nil;
        output_ = nil;
        handler_ = nil;
        runtimeErrorObserver_ = nil;
        disconnectObserver_ = nil;

        NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
        if (runtimeErrorObserver != nil) {
            [center removeObserver:runtimeErrorObserver];
        }
        if (disconnectObserver != nil) {
            [center removeObserver:disconnectObserver];
        }
        if (sink == nullptr) {
            return;
        }

        // First the guarantee of stop(): wait for a running callback, forbid any other.
        if (sink->disarm()) {
            [session stopRunning]; // Synchronous.
            [output setSampleBufferDelegate:nil queue:nil];
            // Drains the sample queue: the blocks already queued run (and find the sink disarmed) before
            // stop() returns.
            dispatch_sync(queue_, ^{
            });
        } else {
            // stop() was called from a callback, that is from the sample queue itself, which the
            // interface forbids. Waiting here for the session or for the queue could deadlock: the
            // session is stopped from another thread instead, and keeps its objects alive until then.
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                [session stopRunning];
                [output setSampleBufferDelegate:nil queue:nil];
                (void)handler;
            });
        }
    }

    const std::string deviceId_; ///< Empty: the default camera, resolved at each start().
    const std::string name_;
    const dispatch_queue_t queue_;

    AppleCaptureSinkSlot sinkSlot_;
    AVCaptureSession *session_{nil};
    AVCaptureVideoDataOutput *output_{nil};
    CyRTCCameraFrameHandler *handler_{nil};
    id runtimeErrorObserver_{nil};
    id disconnectObserver_{nil};
};

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------

void enumerateAvFoundationCameras(std::vector<CaptureDeviceInfo> &devices) {
    try {
        @autoreleasepool {
            @try {
                // Collected apart, so that `devices` stays untouched if anything fails half-way.
                std::vector<CaptureDeviceInfo> found;
                NSString *defaultId = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo].uniqueID;
                for (AVCaptureDevice *device in discoverCameras()) {
                    CaptureDeviceInfo info;
                    info.id = toUtf8(device.uniqueID);
                    info.name = toUtf8(device.localizedName);
                    info.kind = CaptureKind::Camera;
                    info.isDefault = defaultId != nil && [device.uniqueID isEqualToString:defaultId];
                    // The size the camera would deliver if it were opened as it is now.
                    AVCaptureDeviceFormat *active = device.activeFormat;
                    if (active != nil && active.formatDescription != NULL) {
                        const CMVideoDimensions size =
                            CMVideoFormatDescriptionGetDimensions(active.formatDescription);
                        info.width = static_cast<int>(size.width);
                        info.height = static_cast<int>(size.height);
                    }
                    found.push_back(std::move(info));
                }
                devices.insert(devices.end(), std::make_move_iterator(found.begin()),
                               std::make_move_iterator(found.end()));
            } @catch (NSException *exception) {
                (void)exception;
            }
        }
    } catch (...) {
    }
}

Result<std::shared_ptr<IVideoCaptureSource>> createAvFoundationCamera(const CameraCaptureOptions &options) {
    Result<std::shared_ptr<IVideoCaptureSource>> result = RtcError::InternalError;
    try {
        @autoreleasepool {
            @try {
                AVCaptureDevice *device = findCamera(options.id);
                if (device == nil && !options.id.empty()) {
                    result = RtcError::InvalidArgument;
                } else {
                    // An empty id with no camera plugged in is not an error yet: the default camera is
                    // looked up again when the source starts.
                    std::string name =
                        device != nil ? toUtf8(device.localizedName) : std::string("Default camera");
                    result = std::make_shared<AvFoundationCamera>(options.id, std::move(name));
                }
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
    return result;
}

} // namespace cyrtc::detail
