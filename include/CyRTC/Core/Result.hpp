#pragma once

/// @file Result.hpp
/// Result<T>: a value or an RtcError. Same shape as cytransport::Result, in the CyRTC error domain.
/// It plays the role of std::expected<T, RtcError>, which is C++23.

#include <CyRTC/Core/Types.hpp>

#include <cassert>
#include <type_traits>
#include <utility>
#include <variant>

namespace cyrtc {

/// Holds either a value of type T or an RtcError other than None.
///
/// @code
/// Result<std::shared_ptr<RtcSession>> call = RtcSession::offer(peerSession);
/// if (!call) {
///     log(toString(call.error()));
///     return;
/// }
/// std::shared_ptr<RtcSession> session = std::move(call).value();
/// @endcode
///
/// Accessing value() on a Result that holds an error is a precondition violation (checked by assert
/// in debug builds), exactly like dereferencing an empty std::optional.
template <class T>
class [[nodiscard]] Result {
    static_assert(!std::is_reference_v<T>, "Result<T&> is not supported");
    static_assert(!std::is_same_v<std::remove_cv_t<T>, RtcError>, "Result<RtcError> is ambiguous");

public:
    using value_type = T;

    /// Success: implicit from anything convertible to T, so `return value;` just works.
    ///
    /// The constraints are written with type traits rather than with the <concepts> library, which
    /// is missing from the libc++ of Android NDK releases older than r26.
    template <class U = T>
        requires std::is_convertible_v<U, T> && (!std::is_same_v<std::remove_cvref_t<U>, Result>) &&
                 (!std::is_same_v<std::remove_cvref_t<U>, RtcError>)
    constexpr Result(U &&value) noexcept(std::is_nothrow_constructible_v<T, U>)
        : storage_(std::in_place_index<0>, std::forward<U>(value)) {}

    /// Failure: implicit from an error code, so `return RtcError::NotSupported;` just works.
    /// RtcError::None carries no value and is not a valid failure: it is stored as InternalError.
    constexpr Result(RtcError error) noexcept
        : storage_(std::in_place_index<1>, error == RtcError::None ? RtcError::InternalError : error) {
        assert(error != RtcError::None && "a Result<T> cannot hold RtcError::None");
    }

    [[nodiscard]] constexpr bool hasValue() const noexcept { return storage_.index() == 0; }
    constexpr explicit operator bool() const noexcept { return hasValue(); }

    /// The error, or RtcError::None when a value is held.
    [[nodiscard]] constexpr RtcError error() const noexcept {
        const RtcError *error = std::get_if<1>(&storage_);
        return error != nullptr ? *error : RtcError::None;
    }

    /// @pre hasValue()
    [[nodiscard]] constexpr T &value() & noexcept {
        assert(hasValue());
        return *std::get_if<0>(&storage_);
    }
    /// @pre hasValue()
    [[nodiscard]] constexpr const T &value() const & noexcept {
        assert(hasValue());
        return *std::get_if<0>(&storage_);
    }
    /// @pre hasValue()
    [[nodiscard]] constexpr T &&value() && noexcept {
        assert(hasValue());
        return std::move(*std::get_if<0>(&storage_));
    }

    /// @pre hasValue()
    [[nodiscard]] constexpr T &operator*() & noexcept { return value(); }
    /// @pre hasValue()
    [[nodiscard]] constexpr const T &operator*() const & noexcept { return value(); }
    /// @pre hasValue()
    [[nodiscard]] constexpr T *operator->() noexcept { return &value(); }
    /// @pre hasValue()
    [[nodiscard]] constexpr const T *operator->() const noexcept { return &value(); }

    /// The value, or `fallback` converted to T when an error is held.
    template <class U>
        requires std::is_convertible_v<U, T> && std::is_copy_constructible_v<T>
    [[nodiscard]] constexpr T valueOr(U &&fallback) const & {
        return hasValue() ? value() : static_cast<T>(std::forward<U>(fallback));
    }

private:
    std::variant<T, RtcError> storage_;
};

/// Outcome of an operation that produces no value. Default-constructed means success.
template <>
class [[nodiscard]] Result<void> {
public:
    using value_type = void;

    /// Success.
    constexpr Result() noexcept = default;

    /// Failure, or success when `error` is RtcError::None.
    constexpr Result(RtcError error) noexcept : error_(error) {}

    [[nodiscard]] constexpr bool hasValue() const noexcept { return error_ == RtcError::None; }
    constexpr explicit operator bool() const noexcept { return hasValue(); }

    /// The error, or RtcError::None on success.
    [[nodiscard]] constexpr RtcError error() const noexcept { return error_; }

private:
    RtcError error_{RtcError::None};
};

/// Outcome of an operation that produces no value.
using Status = Result<void>;

} // namespace cyrtc
