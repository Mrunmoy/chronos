// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file entropy.hpp
/// @brief Injected unpredictability for protocols that need nonces, cookies or keys.
///
/// Chronos contains no entropy source of its own. Integrators supply one (hardware TRNG,
/// OS CSPRNG, or a seeded test double). Callers must treat any error from @ref fill as fatal
/// for the operation that needed the bytes: never send predictable values on the wire.

#pragma once

#include "chronos/core/error.hpp"

#include <cstdint>
#include <span>

namespace chronos::core
{

/// @brief Source of unpredictable bytes (RFC 4086 where spoofing resistance matters).
class random_source
{
public:
    /// @return errc::ok when @p out was completely filled; any other error aborts the caller.
    [[nodiscard]] virtual errc fill(std::span<uint8_t> out) noexcept = 0;

protected:
    ~random_source() = default;
};

} // namespace chronos::core
