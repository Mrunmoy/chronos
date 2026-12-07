// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file error.hpp
/// @brief Error codes and a minimal allocation-free result type shared by every module.

#pragma once

#include <cstdint>
#include <type_traits>
#include <utility>

namespace chronos
{

/// @brief Error codes. Zero is success; every failure is negative so values map cleanly onto
///        C ABI return codes.
enum class errc : int16_t
{
    ok = 0,
    invalid_argument = -1, ///< Caller violated a documented precondition.
    out_of_range = -2,     ///< Value outside the representable or permitted range.
    overflow = -3,         ///< Arithmetic would overflow the result type.
    not_supported = -4,    ///< Capability not provided by this build or platform.
    unavailable = -5,      ///< Dependency (transport, reference, hardware) not present.
    busy = -6,             ///< Resource is in use; retry later.
    would_block = -7,      ///< Operation cannot complete without waiting.
    no_resources = -8,     ///< Caller-provided capacity exhausted.
    timeout = -9,          ///< Deadline expired before completion.
    invalid_state = -10,   ///< Object state does not permit the operation.
    stale = -11,           ///< Handle, data or reference is no longer current.
    rejected = -12,        ///< Input was well-formed but failed validation or policy.
    malformed = -13,       ///< Input failed structural decoding.
    not_found = -14,       ///< Lookup failed.
    cancelled = -15,       ///< Operation was cancelled.
    unsynchronised = -16,  ///< Clock has no trustworthy reference for this request.
    retry = -17,           ///< Transient contention; the call may be repeated.
};

/// @brief Return true when @p e is @ref errc::ok.
[[nodiscard]] constexpr bool ok(errc e) noexcept
{
    return e == errc::ok;
}

/// @brief Value-or-error return type (subset of C++23 std::expected; no exceptions).
/// @tparam T Trivially destructible value type.
template <typename T>
class [[nodiscard]] result
{
public:
    static_assert(std::is_trivially_destructible_v<T>, "result<T> requires trivially destructible T");

    // ── construction ────────────────────────────────────────────

    constexpr result(T value) noexcept // NOLINT(google-explicit-constructor)
        : m_value(std::move(value))
        , m_error(errc::ok)
    {
    }

    constexpr result(errc error) noexcept // NOLINT(google-explicit-constructor)
        : m_value{}
        , m_error(error)
    {
    }

    // ── observers ───────────────────────────────────────────────

    [[nodiscard]] constexpr bool has_value() const noexcept
    {
        return m_error == errc::ok;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return has_value();
    }

    /// @warning Precondition: has_value(). Returns a default value otherwise.
    [[nodiscard]] constexpr const T& value() const noexcept
    {
        return m_value;
    }

    [[nodiscard]] constexpr T value_or(T fallback) const noexcept
    {
        return has_value() ? m_value : fallback;
    }

    [[nodiscard]] constexpr errc error() const noexcept
    {
        return m_error;
    }

private:
    T m_value;
    errc m_error;
};

} // namespace chronos
