#pragma once

/// @file UniqueFd.hpp
/// Owning wrapper around a POSIX file descriptor, shared by the Linux capture backends.

#include <utility>

#include <unistd.h>

namespace cyrtc::detail {

/// Closes the descriptor it holds when it goes out of scope. Move-only; -1 means "empty".
class UniqueFd {
public:
    UniqueFd() noexcept = default;
    explicit UniqueFd(int fd) noexcept : fd_(fd) {}

    UniqueFd(UniqueFd &&other) noexcept : fd_(other.release()) {}
    UniqueFd &operator=(UniqueFd &&other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;

    ~UniqueFd() { reset(); }

    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
    [[nodiscard]] int get() const noexcept { return fd_; }

    /// Gives the descriptor up without closing it.
    [[nodiscard]] int release() noexcept { return std::exchange(fd_, -1); }

    void reset(int fd = -1) noexcept {
        if (fd_ >= 0) {
            // Not retried on EINTR: on Linux the descriptor is released even when close() is
            // interrupted, and a second call could close a descriptor another thread just opened.
            ::close(fd_);
        }
        fd_ = fd;
    }

private:
    int fd_{-1};
};

} // namespace cyrtc::detail
