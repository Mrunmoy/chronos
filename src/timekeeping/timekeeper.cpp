// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/timekeeping/timekeeper.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/u128.hpp"

namespace chronos::timekeeping
{

// ── file-local ──────────────────────────────────────────────────

namespace
{

constexpr int64_t k_ppb_denominator = 1'000'000'000;

[[nodiscard]] uint64_t frac_mask(uint32_t shift) noexcept
{
    return (shift == 0U) ? 0U : ((uint64_t{1} << shift) - 1U);
}

// raw_mult adjusted by a (ppb << 16) frequency offset, rounded to nearest.
[[nodiscard]] uint64_t adjusted_mult(uint64_t raw_mult, int64_t scaled_ppb) noexcept
{
    if (scaled_ppb == 0)
    {
        return raw_mult;
    }
    const uint64_t magnitude =
        (scaled_ppb < 0) ? static_cast<uint64_t>(-scaled_ppb) : static_cast<uint64_t>(scaled_ppb);
    const uint64_t denom = static_cast<uint64_t>(k_ppb_denominator) * frequency_offset::k_scale;
    uint64_t rem = 0;
    bool overflowed = false;
    uint64_t delta = core::mul_div(raw_mult, magnitude, denom, rem, overflowed);
    if (rem >= denom - rem)
    {
        ++delta;
    }
    return (scaled_ppb < 0) ? raw_mult - delta : raw_mult + delta;
}

[[nodiscard]] uint32_t tick_ns(uint64_t hz) noexcept
{
    return static_cast<uint32_t>(core::ticks_to_ns(1U, hz, rounding::up).value_or(0U));
}

} // namespace

// ── construction ────────────────────────────────────────────────

timekeeper::timekeeper(const clocksource::clocksource& source, core::lock_interface& writer_lock,
                       const timekeeper_config& config) noexcept
    : m_source(source)
    , m_lock(writer_lock)
    , m_config(config)
{
}

result<timekeeper::scale_params> timekeeper::scale_for(uint64_t hz) const noexcept
{
    clocksource::clocksource_info info = m_source.info();
    info.frequency_hz = hz;
    if (hz == 0U || m_config.max_update_interval >= info.max_observation_interval())
    {
        return errc::invalid_argument;
    }
    // Fast path covers twice the promised update interval so a late update stays exact.
    const auto interval_ticks =
        core::ns_to_ticks(static_cast<uint64_t>(m_config.max_update_interval.count()), hz);
    if (!interval_ticks)
    {
        return errc::invalid_argument;
    }
    const uint64_t max_input =
        (interval_ticks.value() > UINT64_MAX / 2U) ? UINT64_MAX : interval_ticks.value() * 2U;
    const auto sc =
        core::compute_scale(hz, core::k_ns_per_s, max_input, m_config.max_frequency_adjust_ppm);
    if (!sc)
    {
        return sc.error();
    }
    // A counter running fast within its tolerance legitimately counts more ticks per interval.
    const uint64_t margin =
        (interval_ticks.value() / 1'000'000U + 1U) * info.frequency_tolerance_ppm;
    return scale_params{sc.value().mult, sc.value().max_input, interval_ticks.value() + margin,
                        sc.value().shift};
}

errc timekeeper::init() noexcept
{
    const clocksource::clocksource_info& info = m_source.info();
    if (info.frequency_hz == 0U || info.width_bits == 0U || info.width_bits > 64U ||
        m_config.max_update_interval <= nanoseconds::zero() ||
        m_config.max_frequency_adjust_ppm > 100'000U)
    {
        return errc::invalid_argument;
    }
    const result<scale_params> sc = scale_for(info.frequency_hz);
    if (!sc)
    {
        return sc.error();
    }

    core::scoped_lock guard(m_lock);
    m_resolution_ns.store(tick_ns(info.frequency_hz), std::memory_order_relaxed);
    m_shadow = state{};
    m_shadow.mask = info.mask();
    m_shadow.cycle_last = m_source.read() & m_shadow.mask;
    m_shadow.mult = sc.value().mult;
    m_shadow.raw_mult = sc.value().mult;
    m_shadow.shift = sc.value().shift;
    m_shadow.max_delta = sc.value().max_delta;
    m_late_ticks = sc.value().late_ticks;
    m_shadow.boottime_complete = true;
    m_quality_shadow = clock_quality{};
    m_stats = timekeeper_stats{};
    publish();
    publish_quality();
    return errc::ok;
}

// ── readers ─────────────────────────────────────────────────────

int64_t timekeeper::project(int64_t base, uint64_t frac, uint64_t delta, uint64_t mult,
                            uint32_t shift, uint64_t max_delta) noexcept
{
    // Contract: returns saturated int64 ns. Fast path relies on compute_scale() guaranteeing
    // (delta * mult + frac) fits uint64 when delta <= max_delta; the signed add still uses
    // saturating_add_u64 so bases near INT64_MAX never overflow.
    uint64_t add_ns = 0;
    if (delta <= max_delta) [[likely]]
    {
        add_ns = (delta * mult + frac) >> shift;
    }
    else
    {
        const core::u128 wide = core::add(core::mul_64x64(delta, mult), frac);
        const core::u128 ns = core::shr(wide, shift);
        if (ns.hi != 0U)
        {
            return INT64_MAX;
        }
        add_ns = ns.lo;
    }
    return core::saturating_add_u64(base, add_ns);
}

timekeeper::reading timekeeper::reading_from(const state& s, uint64_t now) const noexcept
{
    // While suspended the counter may keep running; monotonic stays frozen.
    const uint64_t delta = s.suspended ? 0U : core::counter_delta(now, s.cycle_last, s.mask);
    reading r{};
    r.mono = project(s.mono_ns, s.mono_frac, delta, s.mult, s.shift, s.max_delta);
    r.raw = project(s.raw_ns, s.raw_frac, delta, s.raw_mult, s.shift, s.max_delta);
    r.offs_real = s.offs_real;
    r.offs_boot = s.offs_boot;
    r.tai_offset_ns = s.tai_offset_ns;
    r.tai_valid = s.tai_valid;
    return r;
}

timekeeper::reading timekeeper::read_snapshot() const noexcept
{
    for (;;)
    {
        const uint32_t seq = m_published.read_begin();
        const state s = m_published.load();
        // The counter is read inside the section: an update that accumulated past this
        // reading forces a retry, which is what keeps monotonic non-decreasing.
        const uint64_t now = m_source.read();
        if (m_published.read_valid(seq))
        {
            return reading_from(s, now);
        }
    }
}

bool timekeeper::try_read_snapshot(reading& out, uint32_t attempts) const noexcept
{
    for (uint32_t i = 0; i < attempts; ++i)
    {
        const uint32_t seq = m_published.sequence();
        if ((seq & 1U) != 0U)
        {
            continue;
        }
        const state s = m_published.load();
        const uint64_t now = m_source.read();
        if (m_published.read_valid(seq))
        {
            out = reading_from(s, now);
            return true;
        }
    }
    return false;
}

result<nanoseconds> timekeeper::select(const reading& r, clock_id id) noexcept
{
    switch (id)
    {
        case clock_id::raw_monotonic: return nanoseconds{r.raw};
        case clock_id::monotonic: return nanoseconds{r.mono};
        case clock_id::boottime:
        {
            int64_t out = 0;
            if (core::add_overflows(r.mono, r.offs_boot, out))
            {
                return errc::overflow;
            }
            return nanoseconds{out};
        }
        case clock_id::realtime:
        {
            int64_t out = 0;
            if (core::add_overflows(r.mono, r.offs_real, out))
            {
                return errc::overflow;
            }
            return nanoseconds{out};
        }
        case clock_id::tai:
            if (!r.tai_valid)
            {
                return errc::unsynchronised;
            }
            {
                int64_t mid = 0;
                int64_t out = 0;
                if (core::add_overflows(r.mono, r.offs_real, mid) ||
                    core::add_overflows(mid, r.tai_offset_ns, out))
                {
                    return errc::overflow;
                }
                return nanoseconds{out};
            }
    }
    return errc::invalid_argument;
}

raw_monotonic_time timekeeper::raw_monotonic_now() const noexcept
{
    return raw_monotonic_time{nanoseconds{read_snapshot().raw}};
}

monotonic_time timekeeper::monotonic_now() const noexcept
{
    return monotonic_time{nanoseconds{read_snapshot().mono}};
}

boottime_time timekeeper::boottime_now() const noexcept
{
    const reading r = read_snapshot();
    // Bare time_point APIs cannot return errc::overflow; saturate instead of signed UB.
    return boottime_time{core::saturating_add(nanoseconds{r.mono}, nanoseconds{r.offs_boot})};
}

realtime_time timekeeper::realtime_now() const noexcept
{
    const reading r = read_snapshot();
    return realtime_time{core::saturating_add(nanoseconds{r.mono}, nanoseconds{r.offs_real})};
}

result<tai_time> timekeeper::tai_now() const noexcept
{
    const result<nanoseconds> ns = select(read_snapshot(), clock_id::tai);
    if (!ns)
    {
        return ns.error();
    }
    return tai_time{ns.value()};
}

result<nanoseconds> timekeeper::now(clock_id id) const noexcept
{
    return select(read_snapshot(), id);
}

result<nanoseconds> timekeeper::try_now(clock_id id, uint32_t attempts) const noexcept
{
    reading r{};
    if (!try_read_snapshot(r, attempts))
    {
        return errc::retry;
    }
    return select(r, id);
}

realtime_time timekeeper::to_realtime(monotonic_time t) const noexcept
{
    const state s = m_published.read();
    return realtime_time{core::saturating_add(t.time_since_epoch(), nanoseconds{s.offs_real})};
}

clock_quality timekeeper::quality() const noexcept
{
    return m_quality.read();
}

frequency_offset timekeeper::frequency() const noexcept
{
    return frequency_offset{m_published.read().freq_scaled_ppb};
}

nanoseconds timekeeper::resolution() const noexcept
{
    return nanoseconds{m_resolution_ns.load(std::memory_order_relaxed)};
}

bool timekeeper::boottime_includes_suspend() const noexcept
{
    return m_published.read().boottime_complete;
}

uint32_t timekeeper::realtime_generation() const noexcept
{
    return m_published.read().realtime_generation;
}

tick_deadline timekeeper::ticks_for(monotonic_time t) const noexcept
{
    const state s = m_published.read();
    const uint64_t limit = (s.max_delta < s.mask) ? s.max_delta : s.mask;
    const int64_t want = t.time_since_epoch().count();
    const int64_t now_ns = s.mono_ns;
    // Compare before subtracting: want - now_ns overflows for representational extremes
    // (e.g. INT64_MIN deadline after a positive mono_ns; UBSan INT64_MIN case).
    if (want <= now_ns)
    {
        return tick_deadline{ticks{s.cycle_last}, false};
    }
    // want > now_ns => mathematical difference is in [1, 2^64-1] and equals the unsigned wrap.
    const uint64_t target = static_cast<uint64_t>(want) - static_cast<uint64_t>(now_ns);
    // Smallest delta with (delta * mult + frac) >> shift >= target.
    core::u128 need = core::shl(core::u128{0, target}, s.shift);
    const uint64_t borrow = (need.lo < s.mono_frac) ? 1U : 0U;
    need.lo -= s.mono_frac;
    need.hi -= borrow;
    uint64_t rem = 0;
    const core::u128 q = core::div_128_64(need, s.mult, rem);
    uint64_t delta = q.lo;
    const bool too_far = q.hi != 0U || (rem != 0U && delta == UINT64_MAX);
    if (!too_far && rem != 0U)
    {
        ++delta;
    }
    if (too_far || delta > limit)
    {
        return tick_deadline{ticks{(s.cycle_last + limit) & s.mask}, true};
    }
    return tick_deadline{ticks{(s.cycle_last + delta) & s.mask}, false};
}

// ── writers ─────────────────────────────────────────────────────

void timekeeper::accumulate(state& s, uint64_t now) noexcept
{
    const uint64_t delta = core::counter_delta(now, s.cycle_last, s.mask);
    if (delta > m_stats.max_update_delta_ticks)
    {
        m_stats.max_update_delta_ticks = delta;
    }
    if (delta > m_late_ticks)
    {
        ++m_stats.late_updates;
    }
    const uint64_t fmask = frac_mask(s.shift);

    // Contract: mono_ns / raw_ns accumulate with saturation at INT64_MAX. Wide multiply-shift
    // is exact; only the final narrowing into int64 saturates (never signed overflow UB).
    const core::u128 mono = core::add(core::mul_64x64(delta, s.mult), s.mono_frac);
    const core::u128 mono_ns = core::shr(mono, s.shift);
    if (mono_ns.hi != 0U)
    {
        s.mono_ns = INT64_MAX;
    }
    else
    {
        s.mono_ns = core::saturating_add_u64(s.mono_ns, mono_ns.lo);
    }
    s.mono_frac = mono.lo & fmask;

    const core::u128 raw = core::add(core::mul_64x64(delta, s.raw_mult), s.raw_frac);
    const core::u128 raw_ns = core::shr(raw, s.shift);
    if (raw_ns.hi != 0U)
    {
        s.raw_ns = INT64_MAX;
    }
    else
    {
        s.raw_ns = core::saturating_add_u64(s.raw_ns, raw_ns.lo);
    }
    s.raw_frac = raw.lo & fmask;

    s.cycle_last = now;
}

uint64_t timekeeper::begin_write() noexcept
{
    m_published.write_begin();
    return m_source.read() & m_shadow.mask;
}

void timekeeper::end_write() noexcept
{
    m_published.write_end(m_shadow);
}

void timekeeper::publish() noexcept
{
    m_published.write(m_shadow);
}

void timekeeper::publish_quality() noexcept
{
    m_quality.write(m_quality_shadow);
}

void timekeeper::update() noexcept
{
    core::scoped_lock guard(m_lock);
    const uint64_t now = begin_write();
    if (!m_shadow.suspended)
    {
        accumulate(m_shadow, now);
    }
    ++m_stats.updates;
    end_write();
}

errc timekeeper::set_frequency(frequency_offset offset) noexcept
{
    const int64_t limit =
        int64_t{m_config.max_frequency_adjust_ppm} * 1000 * frequency_offset::k_scale;
    if (offset.scaled_ppb > limit || offset.scaled_ppb < -limit)
    {
        return errc::out_of_range;
    }
    core::scoped_lock guard(m_lock);
    const uint64_t now = begin_write();
    if (!m_shadow.suspended)
    {
        accumulate(m_shadow, now);
    }
    m_shadow.freq_scaled_ppb = offset.scaled_ppb;
    m_shadow.mult = adjusted_mult(m_shadow.raw_mult, offset.scaled_ppb);
    ++m_stats.frequency_changes;
    end_write();
    return errc::ok;
}

errc timekeeper::set_source_frequency(uint64_t new_hz) noexcept
{
    if (!clocksource::has_flag(m_source.info().flags,
                               clocksource::clocksource_flags::frequency_may_change))
    {
        return errc::not_supported;
    }
    const result<scale_params> sc = scale_for(new_hz);
    if (!sc)
    {
        return sc.error();
    }
    core::scoped_lock guard(m_lock);
    const uint64_t now = begin_write();
    if (!m_shadow.suspended)
    {
        accumulate(m_shadow, now);
    }
    // Fractions are nanoseconds scaled by 2^shift; carry them into the new fixed-point scale.
    const uint32_t old_shift = m_shadow.shift;
    const uint32_t new_shift = sc.value().shift;
    const auto rescale = [&](uint64_t frac) noexcept
    { return core::shr(core::shl(core::u128{0, frac}, new_shift), old_shift).lo; };
    m_shadow.mono_frac = rescale(m_shadow.mono_frac);
    m_shadow.raw_frac = rescale(m_shadow.raw_frac);
    m_shadow.shift = new_shift;
    m_shadow.raw_mult = sc.value().mult;
    m_shadow.mult = adjusted_mult(m_shadow.raw_mult, m_shadow.freq_scaled_ppb);
    m_shadow.max_delta = sc.value().max_delta;
    m_late_ticks = sc.value().late_ticks;
    m_resolution_ns.store(tick_ns(new_hz), std::memory_order_relaxed);
    ++m_stats.frequency_changes;
    end_write();
    return errc::ok;
}

errc timekeeper::step_realtime(nanoseconds delta) noexcept
{
    core::scoped_lock guard(m_lock);
    const step_policy& p = m_config.realtime_steps;
    const bool too_large = (delta > p.max_step) || (delta < -p.max_step);
    if (m_shadow.realtime_set && ((delta < nanoseconds::zero() && !p.allow_backward) || too_large))
    {
        ++m_stats.rejected_steps;
        return errc::rejected;
    }
    int64_t offs = 0;
    if (core::add_overflows(m_shadow.offs_real, delta.count(), offs))
    {
        return errc::overflow;
    }
    m_shadow.offs_real = offs;
    m_shadow.realtime_set = true;
    ++m_shadow.realtime_generation;
    ++m_stats.realtime_steps;
    publish();
    return errc::ok;
}

errc timekeeper::set_realtime(realtime_time t) noexcept
{
    // Sample and step under one lock so a concurrent set/step cannot change offs_real
    // between the delta computation and the apply (lost absolute sets).
    core::scoped_lock guard(m_lock);
    const reading r = reading_from(m_shadow, m_source.read() & m_shadow.mask);
    int64_t current = 0;
    if (core::add_overflows(r.mono, r.offs_real, current))
    {
        return errc::overflow;
    }
    int64_t delta_count = 0;
    if (core::sub_overflows(t.time_since_epoch().count(), current, delta_count))
    {
        return errc::overflow;
    }
    const nanoseconds delta{delta_count};
    const step_policy& p = m_config.realtime_steps;
    const bool too_large = (delta > p.max_step) || (delta < -p.max_step);
    if (m_shadow.realtime_set && ((delta < nanoseconds::zero() && !p.allow_backward) || too_large))
    {
        ++m_stats.rejected_steps;
        return errc::rejected;
    }
    int64_t offs = 0;
    if (core::add_overflows(m_shadow.offs_real, delta_count, offs))
    {
        return errc::overflow;
    }
    m_shadow.offs_real = offs;
    m_shadow.realtime_set = true;
    ++m_shadow.realtime_generation;
    ++m_stats.realtime_steps;
    publish();
    return errc::ok;
}

errc timekeeper::set_tai_offset(int16_t tai_minus_utc_s) noexcept
{
    if (tai_minus_utc_s < 0)
    {
        return errc::out_of_range;
    }
    core::scoped_lock guard(m_lock);
    m_shadow.tai_offset_ns = int64_t{tai_minus_utc_s} * 1'000'000'000;
    m_shadow.tai_valid = true;
    m_quality_shadow.tai_offset_s = tai_minus_utc_s;
    m_quality_shadow.tai_offset_valid = true;
    publish();
    publish_quality();
    return errc::ok;
}

void timekeeper::set_quality(const clock_quality& q) noexcept
{
    core::scoped_lock guard(m_lock);
    m_quality_shadow = q;
    if (q.tai_offset_valid && q.tai_offset_s >= 0)
    {
        m_shadow.tai_offset_ns = int64_t{q.tai_offset_s} * 1'000'000'000;
        m_shadow.tai_valid = true;
        publish();
    }
    else if (m_shadow.tai_valid)
    {
        // Quality updates that carry no TAI information keep the known offset.
        m_quality_shadow.tai_offset_valid = true;
        m_quality_shadow.tai_offset_s =
            static_cast<int16_t>(m_shadow.tai_offset_ns / 1'000'000'000);
    }
    publish_quality();
}

void timekeeper::set_step_policy(const step_policy& p) noexcept
{
    core::scoped_lock guard(m_lock);
    m_config.realtime_steps = p;
}

errc timekeeper::suspend() noexcept
{
    core::scoped_lock guard(m_lock);
    if (m_shadow.suspended)
    {
        return errc::invalid_state;
    }
    const uint64_t now = begin_write();
    accumulate(m_shadow, now);
    m_suspend_cycle = now;
    m_shadow.suspended = true;
    end_write();
    return errc::ok;
}

errc timekeeper::resume(const nanoseconds* slept) noexcept
{
    core::scoped_lock guard(m_lock);
    if (!m_shadow.suspended)
    {
        return errc::invalid_state;
    }
    const uint64_t now = begin_write();
    int64_t slept_ns = 0;
    if (slept != nullptr && *slept >= nanoseconds::zero())
    {
        slept_ns = slept->count();
    }
    else if (clocksource::has_flag(m_source.info().flags,
                                   clocksource::clocksource_flags::continues_in_suspend))
    {
        // Correct only if the suspend lasted less than one counter period; integrators with
        // narrow counters and long suspends must pass the measured duration instead.
        const uint64_t delta = core::counter_delta(now, m_suspend_cycle, m_shadow.mask);
        slept_ns = project(0, 0, delta, m_shadow.raw_mult, m_shadow.shift, m_shadow.max_delta);
    }
    else
    {
        // Unknown sleep: boottime and realtime are both now behind by an unknown amount.
        m_shadow.boottime_complete = false;
        if (m_quality_shadow.state != sync_state::uninitialised)
        {
            m_quality_shadow.state = sync_state::unsynchronised;
        }
        m_quality_shadow.max_error = nanoseconds::max();
        m_quality_shadow.est_error = nanoseconds::max();
    }
    int64_t new_boot = 0;
    int64_t new_real = 0;
    if (core::add_overflows(m_shadow.offs_boot, slept_ns, new_boot) ||
        core::add_overflows(m_shadow.offs_real, slept_ns, new_real))
    {
        // Close the seqlock write section without committing offset changes; stay suspended
        // so the integrator can retry with a smaller measured sleep.
        end_write();
        return errc::overflow;
    }
    m_shadow.offs_boot = new_boot;
    // The realtime offset is relative to monotonic, which excluded the suspend.
    if (new_real != m_shadow.offs_real)
    {
        m_shadow.offs_real = new_real;
        // Tickless / sync_realtime keys off this generation; a silent offs_real change
        // would leave realtime-absolute timers on the pre-suspend grid.
        ++m_shadow.realtime_generation;
    }
    m_shadow.cycle_last = now;
    m_shadow.suspended = false;
    end_write();
    publish_quality();
    return errc::ok;
}

timekeeper_stats timekeeper::stats() const noexcept
{
    core::scoped_lock guard(m_lock);
    return m_stats;
}

} // namespace chronos::timekeeping
