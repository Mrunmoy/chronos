// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/linux/timerfd_clockevent.hpp"

#include <poll.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>

namespace chronos::adapters::linux_host
{
namespace
{

constexpr uint64_t k_ns_per_s = 1'000'000'000U;

timespec to_timespec(uint64_t ns) noexcept
{
    timespec ts{};
    ts.tv_sec = static_cast<time_t>(ns / k_ns_per_s);
    ts.tv_nsec = static_cast<long>(ns % k_ns_per_s);
    return ts;
}

} // namespace

timerfd_clockevent::timerfd_clockevent(const posix_clocksource& source) noexcept
    : m_source(source)
{
    m_info.source_frequency_hz = source.info().frequency_hz;
    m_info.features = clockevent::clockevent_features::oneshot;
    if (source.which() != posix_clock::monotonic_raw)
    {
        m_info.features = m_info.features | clockevent::clockevent_features::absolute;
    }
    if (source.which() != posix_clock::boottime)
    {
        m_info.features = m_info.features | clockevent::clockevent_features::stops_in_suspend;
    }
    m_info.min_delta_ticks = 1U;
    // Far beyond any timekeeper update interval; keeps delta arithmetic clear of time_t limits.
    m_info.max_delta_ticks = uint64_t{1} << 62U;
}

timerfd_clockevent::~timerfd_clockevent()
{
    close();
}

errc timerfd_clockevent::open() noexcept
{
    if (m_fd >= 0)
    {
        return errc::invalid_state;
    }
    const int clock = (m_source.which() == posix_clock::monotonic_raw)
                          ? CLOCK_MONOTONIC
                          : to_clockid(m_source.which());
    m_fd = timerfd_create(clock, TFD_NONBLOCK | TFD_CLOEXEC);
    return (m_fd >= 0) ? errc::ok : errc::unavailable;
}

void timerfd_clockevent::close() noexcept
{
    if (m_fd >= 0)
    {
        ::close(m_fd);
        m_fd = -1;
    }
    m_armed = false;
}

const clockevent::clockevent_info& timerfd_clockevent::info() const noexcept
{
    return m_info;
}

void timerfd_clockevent::set_handler(clockevent::clockevent_handler* handler) noexcept
{
    m_handler = handler;
}

errc timerfd_clockevent::arm(uint64_t now) noexcept
{
    itimerspec spec{};
    int flags = 0;
    if (m_deadline <= now)
    {
        // Past or present deadline: fire on the next loop iteration (a zero it_value disarms).
        spec.it_value.tv_nsec = 1;
    }
    else if (m_source.which() == posix_clock::monotonic_raw)
    {
        spec.it_value = to_timespec(m_deadline - now);
    }
    else
    {
        spec.it_value = to_timespec(m_deadline);
        flags = TFD_TIMER_ABSTIME;
    }
    return (timerfd_settime(m_fd, flags, &spec, nullptr) == 0) ? errc::ok : errc::unavailable;
}

errc timerfd_clockevent::program(ticks deadline) noexcept
{
    if (m_fd < 0)
    {
        return errc::unavailable;
    }
    const uint64_t now = m_source.read();
    if (deadline.value > now && deadline.value - now > m_info.max_delta_ticks)
    {
        return errc::out_of_range;
    }
    m_deadline = deadline.value;
    m_armed = true;
    const errc e = arm(now);
    if (e != errc::ok)
    {
        m_armed = false;
    }
    return e;
}

void timerfd_clockevent::cancel() noexcept
{
    m_armed = false;
    if (m_fd >= 0)
    {
        const itimerspec zero{};
        timerfd_settime(m_fd, 0, &zero, nullptr);
        // Drop an expiry that may already be pending so the next dispatch() does not see it.
        uint64_t expirations = 0;
        while (::read(m_fd, &expirations, sizeof(expirations)) < 0 && errno == EINTR)
        {
        }
    }
}

bool timerfd_clockevent::dispatch() noexcept
{
    if (m_fd < 0)
    {
        return false;
    }
    uint64_t expirations = 0;
    ssize_t n = -1;
    do
    {
        n = ::read(m_fd, &expirations, sizeof(expirations));
    } while (n < 0 && errno == EINTR);
    if (n != static_cast<ssize_t>(sizeof(expirations)) || !m_armed)
    {
        ++m_stats.spurious;
        return false;
    }
    const uint64_t now = m_source.read();
    if (now < m_deadline)
    {
        ++m_stats.early_rearms;
        if (arm(now) != errc::ok)
        {
            // Cannot re-arm: deliver now rather than lose the expiry (late is permitted).
            m_armed = false;
            ++m_stats.fires;
            if (m_handler != nullptr)
            {
                m_handler->on_clockevent(ticks{now});
            }
            return true;
        }
        return false;
    }
    m_armed = false;
    ++m_stats.fires;
    if (m_handler != nullptr)
    {
        m_handler->on_clockevent(ticks{now});
    }
    return true;
}

errc timerfd_clockevent::wait(milliseconds timeout) noexcept
{
    if (m_fd < 0)
    {
        return errc::unavailable;
    }
    pollfd p{};
    p.fd = m_fd;
    p.events = POLLIN;
    const int r = ::poll(&p, 1, static_cast<int>(timeout.count()));
    if (r < 0)
    {
        return (errno == EINTR) ? errc::timeout : errc::unavailable;
    }
    if (r == 0)
    {
        return errc::timeout;
    }
    return dispatch() ? errc::ok : errc::timeout;
}

} // namespace chronos::adapters::linux_host
