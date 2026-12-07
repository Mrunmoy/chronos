// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file mmio.hpp
/// @brief Volatile MMIO helpers for Cortex-A9 MPCore peripherals.
///
/// Compiles on any host so adapter logic is unit-testable with injected register
/// bindings; executing the hardware bindings is only meaningful on A-profile.

#pragma once

#include <cstdint>

namespace chronos::adapters::cortex_a9
{

namespace detail
{
[[nodiscard]] inline volatile uint32_t& reg(uintptr_t address) noexcept
{
    return *reinterpret_cast<volatile uint32_t*>(address);
}
} // namespace detail

} // namespace chronos::adapters::cortex_a9
