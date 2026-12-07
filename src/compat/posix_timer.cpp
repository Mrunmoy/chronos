// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/posix_timer.h"

#include "chronos/compat/clock_api.hpp"
#include "chronos/compat/posix_timer_pool.hpp"
#include "chronos/core/arithmetic.hpp"

#include <cerrno>
#include <cstdint>

namespace chronos::compat
{

namespace
{

constexpr int64_t k_ns_per_s = 1'000'000'000;
constexpr uint32_t k_index_bits = 8U;
constexpr uint32_t k_index_mask = (1U << k_index_bits) - 1U;
constexpr uint32_t k_generation_span = 0x00FF'FFFFU; // 24-bit generation field, never 0

constinit registry_slot<posix_timer_pool> g_pool;

// Queue generations skip zero; fold them onto 1..2^24-1 so an id is never 0 in that field.
[[nodiscard]] constexpr uint32_t encode_generation(uint32_t generation) noexcept
{
    return ((generation - 1U) % k_generation_span) + 1U;
}

// Non-negative timespec to nanoseconds; rejects tv_nsec outside [0, 1e9), negative values and
// values beyond the int64 nanosecond range.
[[nodiscard]] result<nanoseconds> non_negative_ns(const timespec& ts) noexcept
{
    if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= k_ns_per_s)
    {
        return errc::invalid_argument;
    }
    int64_t ns = 0;
    if (core::mul_overflows(static_cast<int64_t>(ts.tv_sec), k_ns_per_s, ns) ||
        core::add_overflows(ns, static_cast<int64_t>(ts.tv_nsec), ns))
    {
        return errc::invalid_argument;
    }
    return nanoseconds{ns};
}

// Non-negative nanoseconds only.
[[nodiscard]] timespec to_timespec(nanoseconds ns) noexcept
{
    timespec ts{};
    ts.tv_sec = static_cast<time_t>(ns.count() / k_ns_per_s);
    ts.tv_nsec = static_cast<long>(ns.count() % k_ns_per_s);
    return ts;
}

[[nodiscard]] int timer_errno(errc e) noexcept
{
    switch (e)
    {
    case errc::ok: return 0;
    case errc::unavailable: return ENOSYS;
    case errc::no_resources: return EAGAIN;
    default: return EINVAL;
    }
}

} // namespace

// ── pool ────────────────────────────────────────────────────────

posix_timer_pool::posix_timer_pool(timers::timer_queue& queue, std::span<record> records) noexcept
    : m_queue(queue)
    , m_records(records)
    , m_dispatcher(*this)
{
}

void posix_timer_pool::dispatcher::on_timer(const timers::expiry_event& event) noexcept
{
    // Only CHRONOS_SIGEV_CALLBACK timers carry this callback. The slot cannot be reused while
    // its callback runs (the queue recycles it afterwards), so the record is this timer's.
    const record& r = m_pool.m_records[event.handle.index];
    if (r.function != nullptr)
    {
        r.function(r.value);
    }
}

errc posix_timer_pool::lookup(chronos_timer_t id, timers::timer_handle& h,
                              const record*& r) const noexcept
{
    const uint32_t index = id & k_index_mask;
    const uint32_t generation = id >> k_index_bits;
    if (index >= m_records.size() || generation == 0U)
    {
        return errc::invalid_argument;
    }
    const record& rec = m_records[index];
    const uint32_t full = rec.generation.load(std::memory_order_acquire);
    if (full == 0U || encode_generation(full) != generation)
    {
        return errc::invalid_argument;
    }
    h = timers::timer_handle{index, full};
    r = &rec;
    return errc::ok;
}

result<chronos_timer_t> posix_timer_pool::create(clockid_t clock,
                                                 const chronos_sigevent* sev) noexcept
{
    const result<clock_id> id = from_posix_clock(clock);
    if (!id || (id.value() != clock_id::monotonic && id.value() != clock_id::realtime))
    {
        return errc::invalid_argument;
    }
    if (sev == nullptr)
    {
        return errc::invalid_argument; // POSIX default is a signal, which Chronos does not send
    }
    const bool callback = sev->sigev_notify == CHRONOS_SIGEV_CALLBACK;
    if ((!callback && sev->sigev_notify != CHRONOS_SIGEV_NONE) ||
        (callback && sev->sigev_notify_function == nullptr))
    {
        return errc::invalid_argument;
    }
    if (m_records.size() != m_queue.capacity() || m_records.size() > k_max_capacity)
    {
        return errc::invalid_state;
    }

    timers::timer_config cfg{};
    cfg.callback = callback ? &m_dispatcher : nullptr;
    cfg.policy = timers::periodic_policy::coalesce;
    const result<timers::timer_handle> h = m_queue.create(cfg);
    if (!h)
    {
        return h.error();
    }
    // The slot is exclusively ours until destroy(): fill the record, then publish it.
    record& rec = m_records[h.value().index];
    rec.clock = id.value();
    rec.function = callback ? sev->sigev_notify_function : nullptr;
    rec.value = sev->sigev_value;
    rec.generation.store(h.value().generation, std::memory_order_release);
    return (encode_generation(h.value().generation) << k_index_bits) | h.value().index;
}

errc posix_timer_pool::current_setting(timers::timer_handle h,
                                       chronos_itimerspec& out) const noexcept
{
    const result<timers::timer_status> s = m_queue.status(h);
    if (!s)
    {
        return s.error();
    }
    out = chronos_itimerspec{};
    if (!s.value().armed)
    {
        return errc::ok;
    }
    const result<nanoseconds> now = compat::now(clock_id::monotonic);
    if (!now)
    {
        return now.error();
    }
    nanoseconds left = core::saturating_sub(s.value().next_expiry.time_since_epoch(), now.value());
    if (left < nanoseconds{1})
    {
        left = nanoseconds{1}; // POSIX: an armed timer never reports zero (that means disarmed)
    }
    out.it_value = to_timespec(left);
    out.it_interval = to_timespec(s.value().period);
    return errc::ok;
}

errc posix_timer_pool::settime(chronos_timer_t id, int flags, const chronos_itimerspec& value,
                               chronos_itimerspec* old_value) noexcept
{
    timers::timer_handle h{};
    const record* r = nullptr;
    errc e = lookup(id, h, r);
    if (e != errc::ok)
    {
        return e;
    }
    const result<nanoseconds> v = non_negative_ns(value.it_value);
    const result<nanoseconds> period = non_negative_ns(value.it_interval);
    if (!v || !period)
    {
        return errc::invalid_argument;
    }
    if (old_value != nullptr)
    {
        e = current_setting(h, *old_value);
        if (e != errc::ok)
        {
            return e;
        }
    }
    if (v.value() == nanoseconds::zero())
    {
        const result<timers::cancel_result> c = m_queue.cancel(h);
        return c ? errc::ok : c.error();
    }
    if ((flags & CHRONOS_TIMER_ABSTIME) != 0)
    {
        return (r->clock == clock_id::realtime)
                   ? m_queue.arm_at_realtime(h, realtime_time{v.value()}, period.value())
                   : m_queue.arm_at(h, monotonic_time{v.value()}, period.value());
    }
    // Relative timers run on the monotonic clock whatever their clock (realtime steps do not
    // affect them; POSIX XSH clock_settime).
    const result<nanoseconds> now = compat::now(clock_id::monotonic);
    if (!now)
    {
        return now.error();
    }
    return m_queue.arm_after(h, monotonic_time{now.value()}, v.value(), period.value());
}

errc posix_timer_pool::gettime(chronos_timer_t id, chronos_itimerspec& value) const noexcept
{
    timers::timer_handle h{};
    const record* r = nullptr;
    const errc e = lookup(id, h, r);
    return (e != errc::ok) ? e : current_setting(h, value);
}

result<int> posix_timer_pool::getoverrun(chronos_timer_t id) const noexcept
{
    timers::timer_handle h{};
    const record* r = nullptr;
    const errc e = lookup(id, h, r);
    if (e != errc::ok)
    {
        return e;
    }
    const result<timers::timer_status> s = m_queue.status(h);
    if (!s)
    {
        return s.error();
    }
    const uint32_t overrun = s.value().last_overrun;
    return (overrun > static_cast<uint32_t>(CHRONOS_DELAYTIMER_MAX))
               ? static_cast<int>(CHRONOS_DELAYTIMER_MAX)
               : static_cast<int>(overrun);
}

errc posix_timer_pool::remove(chronos_timer_t id) noexcept
{
    timers::timer_handle h{};
    const record* r = nullptr;
    const errc e = lookup(id, h, r);
    if (e != errc::ok)
    {
        return e;
    }
    // The record keeps its generation: the queue now rejects the handle as stale, and only a
    // later create() of this slot rewrites the record.
    const result<timers::cancel_result> d = m_queue.destroy(h);
    return d ? errc::ok : d.error();
}

// ── registration ────────────────────────────────────────────────

errc register_posix_timer_pool(posix_timer_pool& pool) noexcept
{
    return g_pool.attach(pool);
}

errc unregister_posix_timer_pool(const posix_timer_pool& pool) noexcept
{
    return g_pool.detach(pool);
}

posix_timer_pool* registered_posix_timer_pool() noexcept
{
    return g_pool.get();
}

} // namespace chronos::compat

// ── C ABI ───────────────────────────────────────────────────────

namespace compat = chronos::compat;
using chronos::errc;
using chronos::result;

extern "C" int chronos_timer_create(clockid_t clock, const struct chronos_sigevent* sev,
                                    chronos_timer_t* timerid)
{
    compat::posix_timer_pool* pool = compat::registered_posix_timer_pool();
    if (pool == nullptr)
    {
        return ENOSYS;
    }
    if (timerid == nullptr)
    {
        return EINVAL;
    }
    const result<chronos_timer_t> id = pool->create(clock, sev);
    if (!id)
    {
        return compat::timer_errno(id.error());
    }
    *timerid = id.value();
    return 0;
}

extern "C" int chronos_timer_settime(chronos_timer_t timerid, int flags,
                                     const struct chronos_itimerspec* value,
                                     struct chronos_itimerspec* ovalue)
{
    compat::posix_timer_pool* pool = compat::registered_posix_timer_pool();
    if (pool == nullptr)
    {
        return ENOSYS;
    }
    if (value == nullptr)
    {
        return EINVAL;
    }
    return compat::timer_errno(pool->settime(timerid, flags, *value, ovalue));
}

extern "C" int chronos_timer_gettime(chronos_timer_t timerid, struct chronos_itimerspec* value)
{
    const compat::posix_timer_pool* pool = compat::registered_posix_timer_pool();
    if (pool == nullptr)
    {
        return ENOSYS;
    }
    if (value == nullptr)
    {
        return EINVAL;
    }
    return compat::timer_errno(pool->gettime(timerid, *value));
}

extern "C" int chronos_timer_getoverrun(chronos_timer_t timerid, int* overrun)
{
    const compat::posix_timer_pool* pool = compat::registered_posix_timer_pool();
    if (pool == nullptr)
    {
        return ENOSYS;
    }
    if (overrun == nullptr)
    {
        return EINVAL;
    }
    const result<int> n = pool->getoverrun(timerid);
    if (!n)
    {
        return compat::timer_errno(n.error());
    }
    *overrun = n.value();
    return 0;
}

extern "C" int chronos_timer_delete(chronos_timer_t timerid)
{
    compat::posix_timer_pool* pool = compat::registered_posix_timer_pool();
    if (pool == nullptr)
    {
        return ENOSYS;
    }
    return compat::timer_errno(pool->remove(timerid));
}
