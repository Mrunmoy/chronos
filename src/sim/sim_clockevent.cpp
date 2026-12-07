// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/sim_clockevent.hpp"

namespace chronos::sim
{

sim_clockevent::sim_clockevent(engine& eng, sim_clocksource& source,
                               const sim_clockevent_config& config)
    : m_engine(eng)
    , m_source(source)
    , m_config(config)
    , m_rng(config.seed)
{
    if (config.irq_latency < nanoseconds{0} || config.irq_jitter < nanoseconds{0})
    {
        fatal("sim_clockevent: latency and jitter must be >= 0");
    }
    const uint64_t half = source.info().mask() >> 1U;
    m_info.source_frequency_hz = source.info().frequency_hz;
    m_info.features = config.features;
    m_info.min_delta_ticks = config.min_delta_ticks;
    m_info.max_delta_ticks = (config.max_delta_ticks == 0U || config.max_delta_ticks > half)
                                 ? half
                                 : config.max_delta_ticks;
    m_info.wakeup_latency = config.irq_latency;
}

sim_clockevent::~sim_clockevent()
{
    m_engine.cancel(m_event);
}

errc sim_clockevent::program(ticks deadline) noexcept
{
    if (!clockevent::has_feature(m_info.features, clockevent::clockevent_features::oneshot))
    {
        return errc::not_supported;
    }
    const uint64_t mask = m_source.info().mask();
    const true_time now = m_engine.now();
    const uint64_t now_ext = m_source.extended_at(now);
    const uint64_t delta = (deadline.value - now_ext) & mask;
    if (delta == 0U || delta > (mask >> 1U))
    {
        ++m_stats.programmed;
        ++m_stats.immediate;
        arm(now);
        return errc::ok;
    }
    if (delta < m_info.min_delta_ticks || delta > m_info.max_delta_ticks)
    {
        ++m_stats.rejected;
        return errc::out_of_range;
    }
    ++m_stats.programmed;
    arm(m_source.time_of_extended(now_ext + delta));
    return errc::ok;
}

void sim_clockevent::arm(true_time irq_at)
{
    if (m_event != 0)
    {
        m_engine.cancel(m_event);
        ++m_stats.cancelled;
    }
    nanoseconds latency = m_config.irq_latency;
    if (m_config.irq_jitter > nanoseconds{0})
    {
        latency += nanoseconds{static_cast<int64_t>(
            m_rng.below(static_cast<uint64_t>(m_config.irq_jitter.count()) + 1U))};
    }
    m_fire_at = irq_at + latency;
    m_event = m_engine.schedule_at(m_fire_at,
                                   [this]
                                   {
                                       m_event = 0;
                                       // Draw for every expiry so the stream position does not
                                       // depend on the probability.
                                       const bool lost = m_rng.bernoulli(m_config.miss_probability);
                                       if (m_miss_next > 0U)
                                       {
                                           --m_miss_next;
                                           ++m_stats.missed;
                                           return;
                                       }
                                       if (lost)
                                       {
                                           ++m_stats.missed;
                                           return;
                                       }
                                       if (m_handler != nullptr)
                                       {
                                           ++m_stats.fired;
                                           m_handler->on_clockevent(
                                               ticks{m_source.masked_at(m_engine.now())});
                                       }
                                   });
}

void sim_clockevent::cancel() noexcept
{
    if (m_event != 0)
    {
        m_engine.cancel(m_event);
        m_event = 0;
        ++m_stats.cancelled;
    }
}

} // namespace chronos::sim
