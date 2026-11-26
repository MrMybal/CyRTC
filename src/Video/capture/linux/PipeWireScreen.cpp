/// @file PipeWireScreen.cpp
/// Screen and window capture with PipeWire, on a node handed over by xdg-desktop-portal.
///
/// The whole file compiles to nothing unless CYRTC_HAVE_PIPEWIRE is 1.
///
/// What this backend does not do, on purpose:
/// - It does not talk to the portal. The D-Bus ScreenCast handshake (CreateSession, SelectSources,
///   Start, OpenPipeWireRemote) is the application's job, and so is watching the session's Closed
///   signal: when the user stops the sharing from the desktop shell, the stream merely goes quiet,
///   PipeWire does not necessarily report an error.
/// - It does not accept DMA-BUF buffers, only memory the stream can map (MemPtr, MemFd). The
///   compositor then downloads each frame from the GPU, which costs it some CPU time.
/// - It does not draw the cursor. Whether the cursor is part of the frames was decided by the
///   `cursor_mode` of the portal's SelectSources request: "embedded" shows it, "metadata" sends it
///   as a side channel that is ignored here.
/// - It does not apply SPA_META_VideoCrop: the frame is delivered at the negotiated size.
/// - A source can be started once. The portal's descriptor is a connected socket that PipeWire
///   consumes; after stop(), a new source needs a new OpenPipeWireRemote descriptor.

#if defined(CYRTC_HAVE_PIPEWIRE) && CYRTC_HAVE_PIPEWIRE

#    include "PipeWireScreen.hpp"

#    include "UniqueFd.hpp"

#    include <algorithm>
#    include <array>
#    include <atomic>
#    include <cerrno>
#    include <cmath>
#    include <cstddef>
#    include <cstdint>
#    include <memory>
#    include <mutex>
#    include <new>
#    include <string>
#    include <utility>

// The PipeWire and SPA headers are C headers full of inline functions and GNU extensions (statement
// expressions, compound literals, variadic macro tricks). They are not expected to pass the warning
// level this library is built with.
#    if defined(__GNUC__) || defined(__clang__)
#        pragma GCC diagnostic push
#        pragma GCC diagnostic ignored "-Wpedantic"
#        pragma GCC diagnostic ignored "-Wconversion"
#        pragma GCC diagnostic ignored "-Wsign-conversion"
#        pragma GCC diagnostic ignored "-Wshadow"
#        pragma GCC diagnostic ignored "-Wold-style-cast"
#        pragma GCC diagnostic ignored "-Wunused-parameter"
#        pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#        if defined(__clang__)
#            pragma clang diagnostic ignored "-Wgnu-statement-expression"
#            pragma clang diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#            pragma clang diagnostic ignored "-Wc99-extensions"
#        endif
#    endif

#    include <pipewire/pipewire.h>
#    include <spa/buffer/buffer.h>
#    include <spa/param/format-utils.h>
#    include <spa/param/param.h>
#    include <spa/param/video/format-utils.h>
#    include <spa/pod/builder.h>
#    include <spa/utils/hook.h>

namespace {

/// pw_core_add_listener() is, depending on the PipeWire release, a macro that expands to a GNU
/// statement expression. Calling it from inside the relaxed-diagnostics region keeps that expansion
/// away from the rest of the file.
inline int addCoreListener(pw_core *core, spa_hook *hook, const pw_core_events *events, void *data) {
    return pw_core_add_listener(core, hook, events, data);
}

} // namespace

#    if defined(__GNUC__) || defined(__clang__)
#        pragma GCC diagnostic pop
#    endif

namespace cyrtc::detail {

namespace {

// ---------------------------------------------------------------------------------------------------
// Constants and helpers
// ---------------------------------------------------------------------------------------------------

/// Largest frame dimension offered to the compositor and accepted from it.
constexpr std::uint32_t kMaxDimension = 32768;

/// Size put forward as the preferred one when the caller has none. A screen-cast node has a single
/// native size anyway: the range around it is what really matters.
constexpr std::uint32_t kDefaultWidth = 1920;
constexpr std::uint32_t kDefaultHeight = 1080;

constexpr std::uint32_t kMaxFrameRate = 1000;

/// pw_init() must run before any other PipeWire call. It is never paired with pw_deinit(): the
/// library cannot know whether the application uses PipeWire for something else.
void initPipeWireOnce() {
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
}

/// The CyRTC layout of an SPA video format. SPA names, like CyRTC names, give the byte order in
/// memory. For BGRx and RGBx the fourth byte is padding, not opacity: its value is unspecified.
[[nodiscard]] PixelFormat toPixelFormat(spa_video_format format) noexcept {
    switch (format) {
    case SPA_VIDEO_FORMAT_BGRx:
    case SPA_VIDEO_FORMAT_BGRA:
        return PixelFormat::BGRA;
    case SPA_VIDEO_FORMAT_RGBx:
    case SPA_VIDEO_FORMAT_RGBA:
        return PixelFormat::RGBA;
    case SPA_VIDEO_FORMAT_NV12:
        return PixelFormat::NV12;
    case SPA_VIDEO_FORMAT_I420:
        return PixelFormat::I420;
    case SPA_VIDEO_FORMAT_YUY2:
        return PixelFormat::YUY2;
    case SPA_VIDEO_FORMAT_UYVY:
        return PixelFormat::UYVY;
    default:
        return PixelFormat::Unknown;
    }
}

/// `framesPerSecond` as a fraction, clamped to [1, kMaxFrameRate]; 30/1 when it makes no sense.
[[nodiscard]] spa_fraction toFraction(float framesPerSecond) noexcept {
    double fps = static_cast<double>(framesPerSecond);
    if (!(fps > 0.0)) { // also catches NaN
        fps = 30.0;
    }
    fps = std::clamp(fps, 1.0, static_cast<double>(kMaxFrameRate));
    const double whole = std::round(fps);
    if (std::fabs(fps - whole) < 0.001) {
        return spa_fraction{static_cast<std::uint32_t>(whole), 1};
    }
    return spa_fraction{static_cast<std::uint32_t>(std::lround(fps * 1000.0)), 1000};
}

/// Builds the EnumFormat parameter the stream is connected with: what this source can receive.
/// Returns nullptr when the builder's storage is too small.
[[nodiscard]] const spa_pod *buildFormatOffer(spa_pod_builder &builder, const VideoCaptureFormat &wanted) {
    // The first value of an enumeration is the preferred one. BGRx is what compositors produce
    // natively, so it leads unless the caller asked for something else this source can deliver.
    std::array<spa_video_format, 8> formats{
        SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA,
        SPA_VIDEO_FORMAT_NV12, SPA_VIDEO_FORMAT_I420, SPA_VIDEO_FORMAT_YUY2, SPA_VIDEO_FORMAT_UYVY};
    std::stable_partition(formats.begin(), formats.end(), [&wanted](spa_video_format format) {
        return toPixelFormat(format) == wanted.preferredFormat;
    });

    // The SPA_POD_CHOICE_* macros take addresses, and C++ has no compound literals to take the
    // address of: hence the named objects. They are not const because the builder reads them back
    // through va_arg as pointers to non-const.
    spa_rectangle preferredSize{kDefaultWidth, kDefaultHeight};
    if (wanted.width > 0 && wanted.height > 0) {
        preferredSize.width = std::min(static_cast<std::uint32_t>(wanted.width), kMaxDimension);
        preferredSize.height = std::min(static_cast<std::uint32_t>(wanted.height), kMaxDimension);
    }
    spa_rectangle minSize{1, 1};
    spa_rectangle maxSize{kMaxDimension, kMaxDimension};

    // Screen-cast nodes are variable-rate: they advertise a framerate of 0/1 and bound the real
    // rate with maxFramerate. The framerate range below therefore has to include 0/1, and it is
    // the maxFramerate range that asks the compositor not to exceed the requested rate.
    //
    // NOTE(unverified): the maxFramerate property is written from memory of what other screen-cast
    // consumers send. If a compositor refuses to negotiate, remove that property first.
    spa_fraction rate = toFraction(wanted.framesPerSecond);
    spa_fraction minRate{0, 1};
    spa_fraction maxRate{kMaxFrameRate, 1};

    // push_object / add / pop are plain functions; the more common spa_pod_builder_add_object() is a
    // GNU statement-expression macro. One property per call: a key, then its value, then the 0 that
    // ends the variadic list. An enumeration or a range starts with its default value, hence the
    // repeated first argument.
    spa_pod_frame frame{};
    spa_pod_builder_push_object(&builder, &frame, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(&builder, SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video), 0);
    spa_pod_builder_add(&builder, SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw), 0);
    spa_pod_builder_add(&builder, SPA_FORMAT_VIDEO_format,
                        SPA_POD_CHOICE_ENUM_Id(7, formats[0], formats[0], formats[1], formats[2], formats[3],
                                               formats[4], formats[5]),
                        0);
    spa_pod_builder_add(&builder, SPA_FORMAT_VIDEO_size,
                        SPA_POD_CHOICE_RANGE_Rectangle(&preferredSize, &minSize, &maxSize), 0);
    spa_pod_builder_add(&builder, SPA_FORMAT_VIDEO_framerate,
                        SPA_POD_CHOICE_RANGE_Fraction(&rate, &minRate, &maxRate), 0);
    spa_pod_builder_add(&builder, SPA_FORMAT_VIDEO_maxFramerate,
                        SPA_POD_CHOICE_RANGE_Fraction(&rate, &minRate, &rate), 0);
    return static_cast<const spa_pod *>(spa_pod_builder_pop(&builder, &frame));
}

/// Builds the Buffers parameter sent once the format is known: which kinds of memory are accepted.
/// DMA-BUF is left out, so the compositor has to provide memory the stream can map.
///
/// NOTE(unverified): dataType is sent as a flags choice, as PipeWire's own video examples do. Some
/// consumers send a plain SPA_POD_Int() with the same mask instead; try that if negotiation fails.
[[nodiscard]] const spa_pod *buildBufferRequest(spa_pod_builder &builder) noexcept {
    const int dataTypes = (1 << SPA_DATA_MemPtr) | (1 << SPA_DATA_MemFd);
    spa_pod_frame frame{};
    spa_pod_builder_push_object(&builder, &frame, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers);
    spa_pod_builder_add(&builder, SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(dataTypes), 0);
    return static_cast<const spa_pod *>(spa_pod_builder_pop(&builder, &frame));
}

/// The readable bytes of one spa_data block of a buffer.
struct Block {
    const std::uint8_t *data{nullptr};
    std::uint64_t size{0};
    int stride{0};
};

/// Resolves the valid region of `data` from its chunk. False when the block is not mapped memory,
/// is flagged as corrupted or is empty (compositors send empty buffers for cursor-only updates).
[[nodiscard]] bool mappedBlock(const spa_data &data, Block &block) noexcept {
    if (data.data == nullptr || data.chunk == nullptr) {
        return false;
    }
    if (data.type != SPA_DATA_MemPtr && data.type != SPA_DATA_MemFd) {
        return false;
    }
#    if defined(SPA_CHUNK_FLAG_CORRUPTED)
    if ((static_cast<std::uint32_t>(data.chunk->flags) & SPA_CHUNK_FLAG_CORRUPTED) != 0) {
        return false;
    }
#    endif
    // Never trust the chunk beyond the size of the mapping.
    const std::uint32_t offset = std::min(data.chunk->offset, data.maxsize);
    const std::uint32_t size = std::min(data.chunk->size, data.maxsize - offset);
    if (size == 0) {
        return false;
    }
    block.data = static_cast<const std::uint8_t *>(data.data) + offset;
    block.size = size;
    block.stride = data.chunk->stride;
    return true;
}

/// Bytes spanned by `rows` rows `stride` apart, the last of which is only `rowBytes` long.
[[nodiscard]] std::uint64_t planeSpan(int stride, int rows, int rowBytes) noexcept {
    return static_cast<std::uint64_t>(stride) * static_cast<std::uint64_t>(rows - 1) +
           static_cast<std::uint64_t>(rowBytes);
}

// ---------------------------------------------------------------------------------------------------
// PipeWire objects of one capture run
// ---------------------------------------------------------------------------------------------------

/// Owns the PipeWire objects of one capture run and destroys them in the only valid order. Lives on
/// the heap: PipeWire keeps pointers to the hooks and to the event tables.
struct Session {
    pw_thread_loop *loop{nullptr};
    pw_context *context{nullptr};
    pw_core *core{nullptr};
    pw_stream *stream{nullptr};

    spa_hook coreHook{};
    spa_hook streamHook{};
    pw_core_events coreEvents{};
    pw_stream_events streamEvents{};

    bool coreHooked{false};
    bool streamHooked{false};
    bool loopStarted{false};

    Session() = default;
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    /// Stops and joins the loop thread. No callback runs once this returns. Must not be called from
    /// the loop thread, nor with the loop lock held.
    void stopLoop() noexcept {
        if (loop != nullptr && loopStarted) {
            pw_thread_loop_stop(loop);
            loopStarted = false;
        }
    }

    ~Session() {
        // With the loop thread gone, nothing else touches these objects and no lock is needed.
        // Children go before their parents: stream, core connection, context, and the loop last
        // because the context was created on it. The hooks are removed first so that the events
        // PipeWire emits while destroying an object do not reach the source on this thread.
        stopLoop();
        if (stream != nullptr) {
            if (streamHooked) {
                spa_hook_remove(&streamHook);
            }
            pw_stream_destroy(stream);
        }
        if (core != nullptr) {
            if (coreHooked) {
                spa_hook_remove(&coreHook);
            }
            pw_core_disconnect(core); // also closes the portal's descriptor
        }
        if (context != nullptr) {
            pw_context_destroy(context);
        }
        if (loop != nullptr) {
            pw_thread_loop_destroy(loop);
        }
    }
};

// ---------------------------------------------------------------------------------------------------
// The source
// ---------------------------------------------------------------------------------------------------

class PipeWireScreen final : public IVideoCaptureSource {
public:
    PipeWireScreen(CaptureKind kind, int remoteFd, std::uint32_t nodeId) noexcept
        : kind_(kind), nodeId_(nodeId), remote_(remoteFd) {}
    ~PipeWireScreen() override { teardown(); }

    [[nodiscard]] CaptureKind kind() const noexcept override { return kind_; }

    [[nodiscard]] std::string name() const override {
        try {
            return std::string(kind_ == CaptureKind::Window ? "PipeWire window" : "PipeWire screen") +
                   " (node " + std::to_string(nodeId_) + ")";
        } catch (...) {
            return {};
        }
    }

    Status start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) override;
    void stop() override { teardown(); }
    [[nodiscard]] bool isRunning() const noexcept override { return running_.load(); }

private:
    /// What the last Format parameter settled on. Unknown until the negotiation completes.
    struct Negotiated {
        PixelFormat format{PixelFormat::Unknown};
        int width{0};
        int height{0};
    };

    [[nodiscard]] Status openSession(const VideoCaptureFormat &wanted, Session &session);
    bool teardown() noexcept;

    // C entry points registered with PipeWire; `data` is the source.
    static void onCoreError(void *data, std::uint32_t id, int seq, int res, const char *message) noexcept;
    static void onStreamStateChanged(void *data, pw_stream_state previous, pw_stream_state state,
                                     const char *error) noexcept;
    static void onStreamParamChanged(void *data, std::uint32_t id, const spa_pod *param) noexcept;
    static void onStreamProcess(void *data) noexcept;

    void handleParamChanged(std::uint32_t id, const spa_pod *param) noexcept;
    void handleProcess() noexcept;
    void deliver(const spa_buffer &buffer, TimePoint captureTime) noexcept;
    void fail() noexcept;

    const CaptureKind kind_;
    const std::uint32_t nodeId_;

    /// The portal's PipeWire remote, until the first start() hands it to PipeWire.
    UniqueFd remote_;

    /// True from a successful start() until stop(), or until the capture fails by itself.
    std::atomic<bool> running_{false};

    // Everything below is written by start() and teardown() only while no loop thread exists, and
    // otherwise belongs to the loop thread: starting and stopping the thread loop are the
    // synchronization points.
    std::unique_ptr<Session> session_;
    VideoCaptureCallbacks callbacks_;
    Negotiated negotiated_;
    bool failed_{false};
};

Status PipeWireScreen::start(const VideoCaptureFormat &format, VideoCaptureCallbacks callbacks) {
    if (!callbacks.onFrame) {
        return RtcError::InvalidArgument;
    }
    if (running_.load()) {
        return RtcError::InvalidState;
    }
    // A capture that failed by itself still owns its loop thread and its PipeWire objects.
    if (!teardown()) {
        return RtcError::InvalidState;
    }
    if (!remote_.valid()) {
        // An earlier start() consumed the portal's descriptor: this source cannot capture again.
        return RtcError::CaptureFailure;
    }

    RtcError failure = RtcError::CaptureFailure;
    try {
        initPipeWireOnce();

        auto session = std::make_unique<Session>();
        if (const Status opened = openSession(format, *session); !opened) {
            return opened; // `session` destroys whatever was created
        }

        callbacks_ = std::move(callbacks);
        negotiated_ = Negotiated{};
        failed_ = false;
        session_ = std::move(session);
        running_.store(true);

        // Everything above ran without a loop thread, hence without the loop lock. From here on
        // the stream belongs to that thread.
        //
        // Core/stream setup is complete before the loop starts; subsequent events run on that
        // loop. The isolated native capture test exercises this ordering with actual video buffers.
        if (pw_thread_loop_start(session_->loop) >= 0) {
            session_->loopStarted = true;
            return {};
        }
    } catch (const std::bad_alloc &) {
        failure = RtcError::OutOfMemory;
    } catch (...) {
        // std::system_error from std::call_once: reported as CaptureFailure
    }
    teardown();
    return failure;
}

Status PipeWireScreen::openSession(const VideoCaptureFormat &wanted, Session &session) {
    session.loop = pw_thread_loop_new("cyrtc-screen", nullptr);
    if (session.loop == nullptr) {
        return RtcError::CaptureFailure;
    }
    session.context = pw_context_new(pw_thread_loop_get_loop(session.loop), nullptr, 0);
    if (session.context == nullptr) {
        return RtcError::CaptureFailure;
    }

    // NOTE(unverified): pw_context_connect_fd() is documented to take the descriptor over and to
    // close it "on disconnect or error", which is read here as: also when the call itself fails.
    session.core = pw_context_connect_fd(session.context, remote_.release(), nullptr, 0);
    if (session.core == nullptr) {
        return RtcError::CaptureFailure;
    }
    session.coreEvents.version = PW_VERSION_CORE_EVENTS;
    session.coreEvents.error = &PipeWireScreen::onCoreError;
    session.coreHooked = addCoreListener(session.core, &session.coreHook, &session.coreEvents, this) >= 0;

    pw_properties *properties = pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY,
                                                  "Capture", PW_KEY_MEDIA_ROLE, "Screen", nullptr);
    if (properties == nullptr) {
        return RtcError::OutOfMemory;
    }
    // The stream takes the properties over, whether it can be created or not.
    session.stream = pw_stream_new(session.core, "cyrtc-screen-capture", properties);
    if (session.stream == nullptr) {
        return RtcError::CaptureFailure;
    }
    session.streamEvents.version = PW_VERSION_STREAM_EVENTS;
    session.streamEvents.state_changed = &PipeWireScreen::onStreamStateChanged;
    session.streamEvents.param_changed = &PipeWireScreen::onStreamParamChanged;
    session.streamEvents.process = &PipeWireScreen::onStreamProcess;
    pw_stream_add_listener(session.stream, &session.streamHook, &session.streamEvents, this);
    session.streamHooked = true;

    std::array<std::uint8_t, 1024> storage{};
    spa_pod_builder builder{};
    spa_pod_builder_init(&builder, storage.data(), static_cast<std::uint32_t>(storage.size()));
    const spa_pod *offer = buildFormatOffer(builder, wanted);
    if (offer == nullptr) {
        return RtcError::InternalError;
    }
    std::array<const spa_pod *, 1> params{offer};

    // MAP_BUFFERS makes the stream mmap MemFd buffers itself, so spa_data::data is always usable.
    // RT_PROCESS is deliberately absent: `process` then runs on the loop thread like every other
    // event, which is what keeps the callbacks of this source from ever running concurrently.
    const auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS);
    if (pw_stream_connect(session.stream, PW_DIRECTION_INPUT, nodeId_, flags, params.data(),
                          static_cast<std::uint32_t>(params.size())) < 0) {
        return RtcError::CaptureFailure;
    }
    return {};
}

bool PipeWireScreen::teardown() noexcept {
    if (session_ != nullptr) {
        if (session_->loopStarted && pw_thread_loop_in_thread(session_->loop)) {
            // stop() called from a callback, which the interface forbids: the loop thread cannot
            // join itself.
            return false;
        }
        // Joined before session_ is cleared: the loop thread reads that pointer.
        session_->stopLoop();
        session_.reset();
    }
    running_.store(false);
    negotiated_ = Negotiated{};
    // Releases whatever the callbacks captured, now that none of them can run any more.
    callbacks_ = VideoCaptureCallbacks{};
    return true;
}

// ---------------------------------------------------------------------------------------------------
// Events, on the loop thread
// ---------------------------------------------------------------------------------------------------
//
// session_ is only published right before the loop thread starts. PipeWire emits some events
// synchronously from pw_stream_connect(), on the thread that calls start(): they find session_ empty
// and are ignored, so that no application callback ever runs on the caller's thread.

void PipeWireScreen::onCoreError(void *data, std::uint32_t id, int /*seq*/, int res,
                                 const char * /*message*/) noexcept {
    auto *self = static_cast<PipeWireScreen *>(data);
    // -EPIPE on the core object is how a lost connection to the PipeWire daemon shows up. Errors
    // on other ids concern single proxies; those of the stream reach it as PW_STREAM_STATE_ERROR.
    if (self->session_ != nullptr && id == PW_ID_CORE && res == -EPIPE) {
        self->fail();
    }
}

void PipeWireScreen::onStreamStateChanged(void *data, pw_stream_state /*previous*/, pw_stream_state state,
                                          const char * /*error*/) noexcept {
    auto *self = static_cast<PipeWireScreen *>(data);
    // Unconnected is the state a stream starts in and never legitimately returns to: seeing it here
    // means the node or the connection went away.
    if (self->session_ != nullptr &&
        (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED)) {
        self->fail();
    }
}

void PipeWireScreen::onStreamParamChanged(void *data, std::uint32_t id, const spa_pod *param) noexcept {
    auto *self = static_cast<PipeWireScreen *>(data);
    if (self->session_ != nullptr) {
        self->handleParamChanged(id, param);
    }
}

void PipeWireScreen::onStreamProcess(void *data) noexcept {
    auto *self = static_cast<PipeWireScreen *>(data);
    if (self->session_ != nullptr) {
        self->handleProcess();
    }
}

void PipeWireScreen::fail() noexcept {
    if (failed_) {
        return; // onError is reported once, and no frame follows it
    }
    failed_ = true;
    // Cleared first, so that an application that looks at isRunning() from onError sees the source
    // stopped. The PipeWire objects are released by the next stop() or start().
    running_.store(false);
    if (callbacks_.onError) {
        try {
            callbacks_.onError(RtcError::CaptureFailure);
        } catch (...) {
            // an exception must not unwind into PipeWire's C frames
        }
    }
}

void PipeWireScreen::handleParamChanged(std::uint32_t id, const spa_pod *param) noexcept {
    // Called with a null param when the format is cleared, and again with a new Format every time
    // the node renegotiates, for instance when a captured window is resized.
    if (param == nullptr || id != SPA_PARAM_Format) {
        return;
    }
    negotiated_ = Negotiated{};

    std::uint32_t mediaType = 0;
    std::uint32_t mediaSubtype = 0;
    spa_video_info_raw info{};
    if (spa_format_parse(param, &mediaType, &mediaSubtype) < 0 || mediaType != SPA_MEDIA_TYPE_video ||
        mediaSubtype != SPA_MEDIA_SUBTYPE_raw || spa_format_video_raw_parse(param, &info) < 0) {
        fail();
        return;
    }
    const PixelFormat format = toPixelFormat(info.format);
    if (format == PixelFormat::Unknown || info.size.width == 0 || info.size.height == 0 ||
        info.size.width > kMaxDimension || info.size.height > kMaxDimension) {
        fail();
        return;
    }
    negotiated_.format = format;
    negotiated_.width = static_cast<int>(info.size.width);
    negotiated_.height = static_cast<int>(info.size.height);

    // The negotiation only completes once the stream has said what buffers it wants.
    std::array<std::uint8_t, 256> storage{};
    spa_pod_builder builder{};
    spa_pod_builder_init(&builder, storage.data(), static_cast<std::uint32_t>(storage.size()));
    const spa_pod *request = buildBufferRequest(builder);
    if (request == nullptr) {
        fail();
        return;
    }
    std::array<const spa_pod *, 1> params{request};
    const auto count = static_cast<std::uint32_t>(params.size());
    if (pw_stream_update_params(session_->stream, params.data(), count) < 0) {
        fail();
    }
}

void PipeWireScreen::handleProcess() noexcept {
    pw_stream *stream = session_->stream;

    // Only the newest frame is worth delivering: whatever queued up while the previous onFrame was
    // running goes straight back to the compositor.
    pw_buffer *newest = nullptr;
    while (pw_buffer *next = pw_stream_dequeue_buffer(stream)) {
        if (newest != nullptr) {
            pw_stream_queue_buffer(stream, newest);
        }
        newest = next;
    }
    if (newest == nullptr) {
        return;
    }
    const TimePoint captureTime = Clock::now();

    if (!failed_ && newest->buffer != nullptr) {
        deliver(*newest->buffer, captureTime);
    }
    pw_stream_queue_buffer(stream, newest);
}

void PipeWireScreen::deliver(const spa_buffer &buffer, TimePoint captureTime) noexcept {
    const PixelFormat format = negotiated_.format;
    if (format == PixelFormat::Unknown || buffer.datas == nullptr || buffer.n_datas == 0) {
        return;
    }
    const int width = negotiated_.width;
    const int height = negotiated_.height;
    const int planes = planeCount(format);

    VideoFrameView view;
    view.format = format;
    view.width = width;
    view.height = height;
    view.captureTime = captureTime;

    if (planes > 1 && buffer.n_datas >= static_cast<std::uint32_t>(planes)) {
        // One memory block per plane, each with its own chunk.
        for (int plane = 0; plane < planes; ++plane) {
            const auto slot = static_cast<std::size_t>(plane);
            Block block;
            if (!mappedBlock(buffer.datas[slot], block)) {
                return;
            }
            const int rowBytes = planeRowBytes(format, plane, width);
            const int stride = block.stride > 0 ? block.stride : rowBytes;
            if (stride < rowBytes ||
                planeSpan(stride, planeRows(format, plane, height), rowBytes) > block.size) {
                return;
            }
            view.planes[slot].data = block.data;
            view.planes[slot].stride = stride;
        }
    } else {
        // A single block. For the packed formats that is the whole story.
        //
        // NOTE(unverified): for NV12 and I420 in a single block, the planes are assumed to follow
        // each other without a gap, the chunk's stride being the luma stride and the chroma stride
        // being derived from it like V4L2 does (same for NV12, half for I420). Compositors only
        // produce the packed RGB formats in practice, so this path has not been seen running.
        Block block;
        if (!mappedBlock(buffer.datas[0], block)) {
            return;
        }
        const int lumaRowBytes = planeRowBytes(format, 0, width);
        // A stride of 0 is taken as "no padding"; bottom-up images (negative stride) are too.
        const int lumaStride = block.stride > 0 ? block.stride : lumaRowBytes;
        if (lumaStride < lumaRowBytes) {
            return;
        }
        std::array<std::uint64_t, 3> offsets{};
        std::array<int, 3> strides{lumaStride, 0, 0};
        std::uint64_t end = planeSpan(lumaStride, height, lumaRowBytes);

        const int chromaStride = format == PixelFormat::I420 ? lumaStride / 2 : lumaStride;
        const int chromaRows = planeRows(format, 1, height);
        std::uint64_t offset = static_cast<std::uint64_t>(lumaStride) * static_cast<std::uint64_t>(height);
        for (int plane = 1; plane < planes; ++plane) {
            const int rowBytes = planeRowBytes(format, plane, width);
            if (chromaStride < rowBytes) {
                return;
            }
            const auto slot = static_cast<std::size_t>(plane);
            offsets[slot] = offset;
            strides[slot] = chromaStride;
            end = offset + planeSpan(chromaStride, chromaRows, rowBytes);
            offset += static_cast<std::uint64_t>(chromaStride) * static_cast<std::uint64_t>(chromaRows);
        }
        // Checked before any plane pointer is formed: a short chunk means a frame this code would
        // read past the end of.
        if (end > block.size) {
            return;
        }
        for (int plane = 0; plane < planes; ++plane) {
            const auto slot = static_cast<std::size_t>(plane);
            view.planes[slot].data = block.data + static_cast<std::size_t>(offsets[slot]);
            view.planes[slot].stride = strides[slot];
        }
    }

    try {
        callbacks_.onFrame(view);
    } catch (...) {
        // an exception must not unwind into PipeWire's C frames
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------------------------------

Result<std::shared_ptr<IVideoCaptureSource>>
createPipeWireScreen(const ScreenCaptureOptions &options) noexcept {
    if (options.kind != CaptureKind::Screen && options.kind != CaptureKind::Window) {
        return RtcError::InvalidArgument;
    }
    // Without the portal's descriptor and node id there is nothing to connect to. Node 0 is the
    // PipeWire core itself, never a video node: it only shows up when the field was left unset.
    if (options.nativeFd < 0 || options.nativeNodeId == 0) {
        return RtcError::InvalidArgument;
    }
    try {
        std::shared_ptr<IVideoCaptureSource> source =
            std::make_shared<PipeWireScreen>(options.kind, options.nativeFd, options.nativeNodeId);
        return source;
    } catch (...) {
        return RtcError::OutOfMemory;
    }
}

} // namespace cyrtc::detail

#endif // CYRTC_HAVE_PIPEWIRE
