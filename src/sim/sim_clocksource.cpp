// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/sim_clocksource.hpp"

#include <utility>

namespace chronos::sim
{

sim_clocksource::sim_clocksource(engine& eng, oscillator& osc, const sim_clocksource_config& config)
    : m_engine(eng)
    , m_osc(osc)
    , m_config(config)
    , m_rng(config.seed)
{
    if (config.width_bits == 0U || config.width_bits > 64U)
    {
        fatal("sim_clocksource: width_bits must be 1..64");
    }
    if (config.quantum_ticks == 0U)
    {
        fatal("sim_clocksource: quantum_ticks must be >= 1");
    }
    if (config.read_latency < nanoseconds{0} || config.read_jitter < nanoseconds{0})
    {
        fatal("sim_clocksource: read latency and jitter must be >= 0");
    }
    m_info.frequency_hz = osc.config().nominal_hz;
    m_info.width_bits = config.width_bits;
    m_info.direction = config.direction;
    m_info.flags = config.flags;
    m_info.read_latency = config.read_latency;
    m_info.frequency_tolerance_ppm = config.frequency_tolerance_ppm;
}

uint64_t sim_clocksource::extended_at(true_time t) const
{
    const uint64_t ticks = m_osc.ticks_at(t);
    return ticks - (ticks % m_config.quantum_ticks);
}

true_time sim_clocksource::time_of_extended(uint64_t extended) const
{
    const uint64_t q = m_config.quantum_ticks;
    const uint64_t rem = extended % q;
    const uint64_t target = rem == 0U ? extended : extended + (q - rem);
    return m_osc.time_at_ticks(target);
}

uint64_t sim_clocksource::raw_register() const
{
    const uint64_t value = masked_at(m_engine.now());
    return m_config.direction == ::chronos::clocksource::count_direction::down
               ? m_info.mask() - value
               : value;
}

uint64_t sim_clocksource::read() const noexcept
{
    ++m_reads;
    nanoseconds delay = m_config.read_latency;
    if (m_config.read_jitter > nanoseconds{0})
    {
        delay += nanoseconds{static_cast<int64_t>(
            m_rng.below(static_cast<uint64_t>(m_config.read_jitter.count()) + 1U))};
    }
    // Accesses complete in order: a jittered sample never precedes the previous one, so
    // back-to-back reads at the same instant cannot run the counter backwards.
    true_time at = m_engine.now() + delay;
    if (at < m_last_sample)
    {
        at = m_last_sample;
    }
    m_last_sample = at;
    const uint64_t value = masked_at(at);
    const uint64_t reg = m_config.direction == ::chronos::clocksource::count_direction::down
                             ? m_info.mask() - value
                             : value;
    // Driver-side normalisation to an up-counting value.
    return m_config.direction == ::chronos::clocksource::count_direction::down ? m_info.mask() - reg
                                                                               : reg;
}

// ── overflow counter ────────────────────────────────────────────

sim_overflow_counter::sim_overflow_counter(engine& eng, sim_clocksource& source,
                                           nanoseconds isr_latency)
    : m_engine(eng)
    , m_source(source)
    , m_latency(isr_latency)
{
    if (source.info().width_bits > 32U)
    {
        fatal("sim_overflow_counter: counter must be at most 32 bits wide");
    }
    if (isr_latency < nanoseconds{0})
    {
        fatal("sim_overflow_counter: latency must be >= 0");
    }
}

sim_overflow_counter::~sim_overflow_counter()
{
    stop();
}

uint32_t sim_overflow_counter::read_low() const noexcept
{
    return static_cast<uint32_t>(m_source.masked_at(m_engine.now()));
}

void sim_overflow_counter::start(std::function<void()> isr)
{
    stop();
    m_isr = std::move(isr);
    const uint32_t width = m_source.info().width_bits;
    m_next_wrap = ((m_source.extended_at(m_engine.now()) >> width) + 1U) << width;
    schedule_wrap();
}

void sim_overflow_counter::stop() noexcept
{
    m_engine.cancel(m_wrap_event);
    m_engine.cancel(m_isr_event);
    m_wrap_event = 0;
    m_isr_event = 0;
}

void sim_overflow_counter::schedule_wrap()
{
    const true_time at = m_source.time_of_extended(m_next_wrap);
    m_wrap_event =
        m_engine.schedule_at(at,
                             [this]
                             {
                                 m_wrap_event = 0;
                                 ++m_wraps;
                                 m_pending = true;
                                 m_next_wrap += uint64_t{1} << m_source.info().width_bits;
                                 if (m_drop > 0U)
                                 {
                                     --m_drop;
                                 }
                                 else if (m_isr_event == 0)
                                 {
                                     m_isr_event = m_engine.schedule_after(m_latency,
                                                                           [this]
                                                                           {
                                                                               m_isr_event = 0;
                                                                               ++m_serviced;
                                                                               if (m_isr)
                                                                               {
                                                                                   m_isr();
                                                                               }
                                                                               m_pending = false;
                                                                           });
                                 }
                                 schedule_wrap();
                             });
}

} // namespace chronos::sim
