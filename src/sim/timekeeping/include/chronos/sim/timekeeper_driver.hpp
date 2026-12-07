// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timekeeper_driver.hpp
/// @brief Runs a timekeeping::timekeeper on a simulated counter: periodic update() as engine
///        events. Available as chronos::sim_timekeeping when chronos::timekeeping is built.

#pragma once

#include "chronos/core/lock.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

namespace chronos::sim
{

class timekeeper_driver
{
public:
    /// @param source Counter (normally a sim_clocksource); must outlive the driver.
    timekeeper_driver(engine& eng, const clocksource::clocksource& source,
                      const timekeeping::timekeeper_config& config = {}) noexcept
        : m_engine(eng)
        , m_timekeeper(source, m_lock, config)
    {
    }

    ~timekeeper_driver()
    {
        stop();
    }

    timekeeper_driver(const timekeeper_driver&) = delete;
    timekeeper_driver& operator=(const timekeeper_driver&) = delete;

    /// @brief init() the timekeeper and call update() every @p period starting one period from
    ///        now (priority -10: before same-instant observers).
    [[nodiscard]] errc start(nanoseconds period)
    {
        const errc e = m_timekeeper.init();
        if (e != errc::ok)
        {
            return e;
        }
        m_event = m_engine.schedule_periodic(m_engine.now() + period, period,
                                             [this] { m_timekeeper.update(); }, -10);
        return errc::ok;
    }

    void stop() noexcept
    {
        m_engine.cancel(m_event);
        m_event = 0;
    }

    [[nodiscard]] timekeeping::timekeeper& tk() noexcept
    {
        return m_timekeeper;
    }

private:
    engine& m_engine;
    core::null_lock m_lock;
    timekeeping::timekeeper m_timekeeper;
    event_id m_event{0};
};

} // namespace chronos::sim
