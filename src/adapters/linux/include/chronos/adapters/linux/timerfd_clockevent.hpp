// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timerfd_clockevent.hpp
/// @brief One-shot clockevent device over a Linux timerfd, driven by the caller's event loop.
///
/// Required platform capabilities: timerfd_create()/timerfd_settime() (Linux >= 2.6.27), poll().
///
/// Pairing: deadlines are in the ticks (nanoseconds) of a @ref posix_clocksource. timerfd cannot
/// run on CLOCK_MONOTONIC_RAW, so for that source the timer is armed relative on CLOCK_MONOTONIC.
/// CLOCK_MONOTONIC may be slewed (faster by up to the host NTP daemon's slew rate), so the
/// timer can expire slightly before the raw deadline; dispatch() re-reads the paired clocksource
/// and re-arms for the remainder instead of firing early. Sources on CLOCK_MONOTONIC or
/// CLOCK_BOOTTIME are armed absolute (TFD_TIMER_ABSTIME) on the same clock.
///
/// Execution model (no threads owned): the integrator polls fd() for POLLIN in its event loop
/// and calls dispatch() when readable (or uses the wait() helper). The "interrupt context" of
/// the clockevent contract is the dispatching thread. program()/cancel()/wait()/dispatch() must
/// run on that one thread (including re-entrant calls from the handler).
///
/// Handler pointer: stored atomically. set_handler(nullptr) from another thread waits until any
/// in-flight on_clockevent returns (CHR-CE-004), except when called from inside the handler
/// itself (re-entrant clear is allowed and must not deadlock).
///
/// Validated: host tests with real short timeouts (label "platform"): immediate firing of past
/// deadlines, firing no earlier than the deadline on monotonic_raw and monotonic sources, cancel,
/// re-arm from inside the handler, handler removal, concurrent removal racing dispatch; driving a
/// timekeeper's update().

#pragma once

#include "chronos/adapters/linux/posix_clocksource.hpp"
#include "chronos/clockevent/clockevent.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <atomic>
#include <cstdint>
#include <thread>

namespace chronos::adapters::linux_host
{

struct timerfd_stats
{
    uint64_t fires{0};       ///< Handler invocations.
    uint64_t early_rearms{0}; ///< Kernel expiries before the paired-clock deadline (re-armed).
    uint64_t spurious{0};    ///< dispatch() calls with nothing to deliver.
};

class timerfd_clockevent final : public clockevent::clockevent_device
{
public:
    /// @param source Paired clocksource; must outlive this object.
    explicit timerfd_clockevent(const posix_clocksource& source) noexcept;
    ~timerfd_clockevent();

    timerfd_clockevent(const timerfd_clockevent&) = delete;
    timerfd_clockevent& operator=(const timerfd_clockevent&) = delete;

    /// @brief Create the timerfd (non-blocking, close-on-exec).
    /// @return errc::ok, errc::invalid_state if already open, errc::unavailable on failure.
    [[nodiscard]] errc open() noexcept;
    void close() noexcept;

    /// @brief File descriptor to poll for POLLIN; -1 when closed.
    [[nodiscard]] int fd() const noexcept
    {
        return m_fd;
    }

    // ── clockevent_device ───────────────────────────────────────

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override;
    void set_handler(clockevent::clockevent_handler* handler) noexcept override;
    /// @return errc::ok, errc::out_of_range beyond max_delta_ticks, errc::unavailable when not
    ///         open or the kernel refuses to arm.
    [[nodiscard]] errc program(ticks deadline) noexcept override;
    void cancel() noexcept override;

    // ── event loop integration ──────────────────────────────────

    /// @brief Consume a pending expiry. Fires the handler once if the paired-clock deadline has
    ///        been reached; otherwise re-arms for the remainder.
    /// @return true when the handler ran.
    bool dispatch() noexcept;

    /// @brief poll() fd() for up to @p timeout and dispatch. Convenience for simple loops/tests.
    /// @return errc::ok when the handler ran, errc::timeout otherwise, errc::unavailable on error.
    [[nodiscard]] errc wait(milliseconds timeout) noexcept;

    [[nodiscard]] bool armed() const noexcept
    {
        return m_armed;
    }
    [[nodiscard]] timerfd_stats stats() const noexcept
    {
        return m_stats;
    }

private:
    [[nodiscard]] errc arm(uint64_t now) noexcept;
    void invoke_handler(ticks now) noexcept;

    const posix_clocksource& m_source;
    clockevent::clockevent_info m_info{};
    std::atomic<clockevent::clockevent_handler*> m_handler{nullptr};
    std::atomic<bool> m_in_callback{false};
    std::atomic<std::thread::id> m_callback_thread{};
    int m_fd{-1};
    uint64_t m_deadline{0};
    bool m_armed{false};
    timerfd_stats m_stats{};
};

} // namespace chronos::adapters::linux_host
