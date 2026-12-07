// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/timers/timer_queue.hpp"

#include "timer_index_impl.hpp"

#include <bit>
#include <cstdint>

namespace chronos::timers
{
namespace
{

constexpr uint32_t k_none = UINT32_MAX;

[[nodiscard]] uint32_t saturate_u32(uint64_t v) noexcept
{
    return v > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(v);
}

[[nodiscard]] int64_t saturating_sub(int64_t a, int64_t b) noexcept
{
    int64_t r = 0;
    if (__builtin_sub_overflow(a, b, &r))
    {
        return b < 0 ? INT64_MAX : INT64_MIN;
    }
    return r;
}

} // namespace

// ── construction ────────────────────────────────────────────────

template <typename Index>
basic_timer_queue<Index>::basic_timer_queue(std::span<slot> slots,
                                            core::lock_interface& writer_lock) noexcept
    : m_slots(slots.data())
    , m_capacity(slots.size() >= UINT32_MAX ? UINT32_MAX - 1U : static_cast<uint32_t>(slots.size()))
    , m_lock(writer_lock)
{
    for (uint32_t i = 0; i < m_capacity; ++i)
    {
        m_slots[i] = slot{};
        m_slots[i].next_free = (i + 1U < m_capacity) ? i + 1U : k_none;
    }
    m_free_head = m_capacity == 0U ? k_none : 0U;
    m_stats.capacity = m_capacity;
}

// ── lifecycle ───────────────────────────────────────────────────

template <typename Index>
result<timer_handle> basic_timer_queue<Index>::create(const timer_config& config) noexcept
{
    core::scoped_lock guard(m_lock);
    if (m_free_head == k_none)
    {
        ++m_stats.exhausted;
        return errc::no_resources;
    }
    const uint32_t id = m_free_head;
    slot& s = m_slots[id];
    m_free_head = s.next_free;
    s.state = detail::slot_state::idle;
    s.callback = config.callback;
    s.context = config.context;
    s.policy = config.policy;
    s.max_catch_up = config.max_catch_up;
    s.period_ns = 0;
    s.realtime = false;
    s.arm_epoch = 0; // the generation already distinguishes earlier occupants
    s.expirations = 0;
    s.missed = 0;
    s.max_lateness_ns = 0;
    s.last_overrun = 0;
    ++m_stats.creates;
    ++m_stats.allocated;
    if (m_stats.allocated > m_stats.high_water)
    {
        m_stats.high_water = m_stats.allocated;
    }
    return timer_handle{id, s.generation};
}

template <typename Index>
result<cancel_result> basic_timer_queue<Index>::destroy(timer_handle h) noexcept
{
    core::scoped_lock guard(m_lock);
    uint32_t id = 0;
    const errc e = lookup(h, id);
    if (e != errc::ok)
    {
        return e;
    }
    slot& s = m_slots[id];
    cancel_result r{};
    disarm_locked(id, r);
    r.callback_active = s.callback_active;
    s.generation = (s.generation == UINT32_MAX) ? 1U : s.generation + 1U;
    ++m_stats.destroys;
    --m_stats.allocated;
    if (s.callback_active)
    {
        s.state = detail::slot_state::zombie;
    }
    else
    {
        release(id);
    }
    publish();
    return r;
}

template <typename Index>
void basic_timer_queue<Index>::release(uint32_t id) noexcept
{
    slot& s = m_slots[id];
    s.state = detail::slot_state::free;
    s.callback = nullptr;
    s.context = nullptr;
    s.next_free = m_free_head;
    m_free_head = id;
}

template <typename Index>
errc basic_timer_queue<Index>::lookup(timer_handle h, uint32_t& id) noexcept
{
    const errc e = lookup_const(h, id);
    if (e == errc::stale)
    {
        ++m_stats.stale_handles;
    }
    return e;
}

template <typename Index>
errc basic_timer_queue<Index>::lookup_const(timer_handle h, uint32_t& id) const noexcept
{
    if (h.index >= m_capacity || h.generation == 0U)
    {
        return errc::invalid_argument;
    }
    const slot& s = m_slots[h.index];
    if (s.generation != h.generation || s.state == detail::slot_state::free ||
        s.state == detail::slot_state::zombie)
    {
        return errc::stale;
    }
    id = h.index;
    return errc::ok;
}

// ── arming ──────────────────────────────────────────────────────

template <typename Index>
void basic_timer_queue<Index>::enqueue(uint32_t id) noexcept
{
    m_slots[id].seq = m_seq++;
    m_index.insert(m_slots, id);
}

template <typename Index>
void basic_timer_queue<Index>::dequeue(uint32_t id) noexcept
{
    m_index.remove(m_slots, id);
}

template <typename Index>
errc basic_timer_queue<Index>::arm_locked(uint32_t id, int64_t expires_ns, int64_t period_ns,
                                          bool realtime, int64_t realtime_ns) noexcept
{
    slot& s = m_slots[id];
    if (s.state == detail::slot_state::armed)
    {
        dequeue(id);
        if (s.realtime)
        {
            --m_realtime_armed;
        }
    }
    else
    {
        ++m_stats.armed;
    }
    s.state = detail::slot_state::armed;
    s.expires_ns = expires_ns;
    s.period_ns = period_ns;
    s.realtime = realtime;
    s.realtime_ns = realtime_ns;
    ++s.arm_epoch;
    if (realtime)
    {
        ++m_realtime_armed;
    }
    enqueue(id);
    ++m_stats.arms;
    publish();
    return errc::ok;
}

template <typename Index>
errc basic_timer_queue<Index>::arm_at(timer_handle h, monotonic_time deadline,
                                      nanoseconds period) noexcept
{
    if (period.count() < 0)
    {
        return errc::invalid_argument;
    }
    // k_no_deadline (INT64_MAX) is the empty-queue sentinel for peek/tickless program().
    if (deadline.time_since_epoch().count() == k_no_deadline)
    {
        return errc::invalid_argument;
    }
    core::scoped_lock guard(m_lock);
    uint32_t id = 0;
    const errc e = lookup(h, id);
    if (e != errc::ok)
    {
        return e;
    }
    return arm_locked(id, deadline.time_since_epoch().count(), period.count(), false, 0);
}

template <typename Index>
errc basic_timer_queue<Index>::arm_after(timer_handle h, monotonic_time now, nanoseconds delay,
                                         nanoseconds period) noexcept
{
    if (delay.count() < 0 || period.count() < 0)
    {
        return errc::invalid_argument;
    }
    int64_t expires = 0;
    if (__builtin_add_overflow(now.time_since_epoch().count(), delay.count(), &expires))
    {
        return errc::overflow;
    }
    if (expires == k_no_deadline)
    {
        return errc::invalid_argument;
    }
    core::scoped_lock guard(m_lock);
    uint32_t id = 0;
    const errc e = lookup(h, id);
    if (e != errc::ok)
    {
        return e;
    }
    return arm_locked(id, expires, period.count(), false, 0);
}

template <typename Index>
errc basic_timer_queue<Index>::arm_at_realtime(timer_handle h, realtime_time deadline,
                                               nanoseconds period) noexcept
{
    if (period.count() < 0)
    {
        return errc::invalid_argument;
    }
    core::scoped_lock guard(m_lock);
    uint32_t id = 0;
    const errc e = lookup(h, id);
    if (e != errc::ok)
    {
        return e;
    }
    const int64_t rt = deadline.time_since_epoch().count();
    int64_t expires = 0;
    if (__builtin_sub_overflow(rt, m_offs_real_ns, &expires))
    {
        return errc::overflow;
    }
    if (expires == k_no_deadline)
    {
        return errc::invalid_argument;
    }
    return arm_locked(id, expires, period.count(), true, rt);
}

template <typename Index>
void basic_timer_queue<Index>::disarm_locked(uint32_t id, cancel_result& out) noexcept
{
    slot& s = m_slots[id];
    ++s.arm_epoch;
    if (s.state != detail::slot_state::armed)
    {
        return;
    }
    dequeue(id);
    if (s.realtime)
    {
        --m_realtime_armed;
        s.realtime = false;
    }
    s.state = detail::slot_state::idle;
    --m_stats.armed;
    ++m_stats.cancels;
    out.was_pending = true;
}

template <typename Index>
result<cancel_result> basic_timer_queue<Index>::cancel(timer_handle h) noexcept
{
    core::scoped_lock guard(m_lock);
    uint32_t id = 0;
    const errc e = lookup(h, id);
    if (e != errc::ok)
    {
        return e;
    }
    cancel_result r{};
    disarm_locked(id, r);
    r.callback_active = m_slots[id].callback_active;
    publish();
    return r;
}

// ── realtime ────────────────────────────────────────────────────

template <typename Index>
uint32_t basic_timer_queue<Index>::set_realtime_offset(nanoseconds offs_real,
                                                       uint32_t generation) noexcept
{
    core::scoped_lock guard(m_lock);
    if (offs_real.count() == m_offs_real_ns && generation == m_realtime_generation)
    {
        return 0;
    }
    m_offs_real_ns = offs_real.count();
    m_realtime_generation = generation;
    uint32_t moved = 0;
    for (uint32_t id = 0; id < m_capacity && moved < m_realtime_armed; ++id)
    {
        slot& s = m_slots[id];
        if (s.state != detail::slot_state::armed || !s.realtime)
        {
            continue;
        }
        // Keep the enqueue sequence: equal deadlines stay in arming order.
        m_index.remove(m_slots, id);
        s.expires_ns = saturating_sub(s.realtime_ns, m_offs_real_ns);
        m_index.insert(m_slots, id);
        ++moved;
    }
    m_stats.realtime_reprojections += moved;
    publish();
    return moved;
}

template <typename Index>
uint32_t basic_timer_queue<Index>::realtime_generation() const noexcept
{
    core::scoped_lock guard(m_lock);
    return m_realtime_generation;
}

// ── queries ─────────────────────────────────────────────────────

template <typename Index>
result<monotonic_time> basic_timer_queue<Index>::next_deadline() const noexcept
{
    core::scoped_lock guard(m_lock);
    const uint32_t id = m_index.min(m_slots);
    if (id == k_none)
    {
        return errc::not_found;
    }
    return monotonic_time{nanoseconds{m_slots[id].expires_ns}};
}

template <typename Index>
monotonic_time basic_timer_queue<Index>::peek_next_deadline() const noexcept
{
    return monotonic_time{nanoseconds{m_next_deadline.read()}};
}

template <typename Index>
void basic_timer_queue<Index>::publish() noexcept
{
    const uint32_t id = m_index.min(m_slots);
    m_next_deadline.write(id == k_none ? k_no_deadline : m_slots[id].expires_ns);
}

template <typename Index>
result<timer_status> basic_timer_queue<Index>::status(timer_handle h) const noexcept
{
    core::scoped_lock guard(m_lock);
    uint32_t id = 0;
    const errc e = lookup_const(h, id);
    if (e != errc::ok)
    {
        return e;
    }
    const slot& s = m_slots[id];
    timer_status st{};
    st.armed = s.state == detail::slot_state::armed;
    st.realtime = st.armed && s.realtime;
    st.callback_active = s.callback_active;
    st.policy = s.policy;
    if (st.armed)
    {
        st.next_expiry = monotonic_time{nanoseconds{s.expires_ns}};
        if (st.realtime)
        {
            st.realtime_expiry = realtime_time{nanoseconds{s.realtime_ns}};
        }
    }
    st.period = nanoseconds{s.period_ns};
    st.arm_epoch = s.arm_epoch;
    st.last_overrun = s.last_overrun;
    st.expirations = s.expirations;
    st.missed = s.missed;
    st.max_lateness = nanoseconds{s.max_lateness_ns};
    return st;
}

template <typename Index>
bool basic_timer_queue<Index>::is_current(const expiry_event& event) const noexcept
{
    core::scoped_lock guard(m_lock);
    uint32_t id = 0;
    if (lookup_const(event.handle, id) != errc::ok)
    {
        return false;
    }
    return m_slots[id].arm_epoch == event.arm_epoch;
}

template <typename Index>
timer_stats basic_timer_queue<Index>::stats() const noexcept
{
    core::scoped_lock guard(m_lock);
    return m_stats;
}

template <typename Index>
void basic_timer_queue<Index>::reset_stats() noexcept
{
    core::scoped_lock guard(m_lock);
    timer_stats fresh{};
    fresh.capacity = m_stats.capacity;
    fresh.allocated = m_stats.allocated;
    fresh.armed = m_stats.armed;
    fresh.high_water = m_stats.allocated;
    m_stats = fresh;
}

// ── dispatch ────────────────────────────────────────────────────

template <typename Index>
void basic_timer_queue<Index>::record(const expiry_event& e, detail::slot_core& s) noexcept
{
    const int64_t late = e.lateness.count();
    s.last_overrun = e.expirations - 1U;
    if (late > s.max_lateness_ns)
    {
        s.max_lateness_ns = late;
    }
    ++m_stats.events;
    m_stats.expirations += e.expirations;
    m_stats.missed += e.missed;
    lateness_stats& l = m_stats.lateness;
    ++l.samples;
    if (e.lateness < l.min)
    {
        l.min = e.lateness;
    }
    if (e.lateness > l.max)
    {
        l.max = e.lateness;
    }
    const auto ulate = static_cast<uint64_t>(late);
    l.sum_ns = (l.sum_ns > UINT64_MAX - ulate) ? UINT64_MAX : l.sum_ns + ulate;
    const auto bucket = static_cast<std::size_t>(std::bit_width(ulate));
    ++l.histogram[bucket < lateness_stats::k_buckets ? bucket : lateness_stats::k_buckets - 1U];
}

template <typename Index>
bool basic_timer_queue<Index>::pop_locked(int64_t now_ns, expiry_event& out) noexcept
{
    const uint32_t head = m_index.min(m_slots);
    if (head == k_none || m_slots[head].expires_ns > now_ns)
    {
        return false;
    }
    const uint32_t id = m_index.pop_min(m_slots); // == head
    slot& s = m_slots[id];

    int64_t deadline = s.expires_ns;
    uint64_t expirations = 1;
    uint64_t missed = 0;
    bool last = true;
    if (s.period_ns > 0)
    {
        const auto period = static_cast<uint64_t>(s.period_ns);
        const uint64_t behind = static_cast<uint64_t>(now_ns) - static_cast<uint64_t>(deadline);
        const uint64_t k = behind / period;
        uint64_t advance = k + 1U;
        switch (s.policy)
        {
            case periodic_policy::skip: missed = k; break;
            case periodic_policy::coalesce: expirations = k + 1U; break;
            case periodic_policy::catch_up:
                if (k > s.max_catch_up)
                {
                    missed = k - s.max_catch_up;
                    // missed * period <= behind, so this stays within [deadline, now].
                    deadline =
                        static_cast<int64_t>(static_cast<uint64_t>(deadline) + missed * period);
                }
                advance = 1U;
                break;
        }
        // Next expiry relative to the event deadline; realtime timers move by the same step.
        uint64_t step_u = 0;
        int64_t next = 0;
        int64_t next_rt = 0;
        const int64_t shift_to_event = deadline - s.expires_ns;
        bool overflow = __builtin_mul_overflow(advance, period, &step_u) || step_u > INT64_MAX;
        if (!overflow)
        {
            const auto step = static_cast<int64_t>(step_u);
            overflow = __builtin_add_overflow(deadline, step, &next);
            if (!overflow && s.realtime)
            {
                int64_t total = 0;
                overflow = __builtin_add_overflow(shift_to_event, step, &total) ||
                           __builtin_add_overflow(s.realtime_ns, total, &next_rt);
            }
        }
        if (!overflow)
        {
            s.expires_ns = next;
            s.realtime_ns = next_rt;
            enqueue(id);
            last = false;
        }
    }
    if (last)
    {
        s.state = detail::slot_state::idle;
        --m_stats.armed;
        if (s.realtime)
        {
            --m_realtime_armed;
            s.realtime = false;
        }
    }

    out.handle = timer_handle{id, s.generation};
    out.context = s.context;
    out.deadline = monotonic_time{nanoseconds{deadline}};
    out.now = monotonic_time{nanoseconds{now_ns}};
    out.lateness = nanoseconds{saturating_sub(now_ns, deadline)}; // >= 0; saturates at int64 max
    out.expirations = saturate_u32(expirations);
    out.missed = saturate_u32(missed);
    out.arm_epoch = s.arm_epoch;
    out.periodic = s.period_ns > 0;
    out.last = last;
    s.expirations += expirations;
    s.missed += missed;
    record(out, s);
    m_stats.expirations += expirations - out.expirations; // exact total despite the u32 field
    m_stats.missed += missed - out.missed;
    publish();
    return true;
}

template <typename Index>
bool basic_timer_queue<Index>::pop_expired(monotonic_time now, expiry_event& out) noexcept
{
    core::scoped_lock guard(m_lock);
    return pop_locked(now.time_since_epoch().count(), out);
}

template <typename Index>
std::size_t basic_timer_queue<Index>::collect_expired(monotonic_time now,
                                                      std::span<expiry_event> out) noexcept
{
    core::scoped_lock guard(m_lock);
    std::size_t n = 0;
    while (n < out.size() && pop_locked(now.time_since_epoch().count(), out[n]))
    {
        ++n;
    }
    return n;
}

template <typename Index>
dispatch_result basic_timer_queue<Index>::process_expired(monotonic_time now,
                                                          uint32_t budget) noexcept
{
    dispatch_result r{};
    {
        core::scoped_lock guard(m_lock);
        if (m_dispatching)
        {
            r.status = errc::busy;
            return r;
        }
        m_dispatching = true;
    }
    const int64_t now_ns = now.time_since_epoch().count();
    while (r.events < budget)
    {
        expiry_event ev{};
        timer_callback* cb = nullptr;
        {
            core::scoped_lock guard(m_lock);
            if (!pop_locked(now_ns, ev))
            {
                break;
            }
            slot& s = m_slots[ev.handle.index];
            cb = s.callback;
            s.callback_active = cb != nullptr;
        }
        ++r.events;
        if (cb == nullptr)
        {
            continue;
        }
        cb->on_timer(ev);
        ++r.callbacks;
        core::scoped_lock guard(m_lock);
        slot& s = m_slots[ev.handle.index];
        s.callback_active = false;
        ++m_stats.callbacks;
        if (s.state == detail::slot_state::zombie)
        {
            release(ev.handle.index);
        }
    }
    core::scoped_lock guard(m_lock);
    m_dispatching = false;
    if (r.events == budget)
    {
        const uint32_t id = m_index.min(m_slots);
        r.more = id != k_none && m_slots[id].expires_ns <= now_ns;
    }
    return r;
}

template class basic_timer_queue<heap_index>;
template class basic_timer_queue<wheel_index>;
template class basic_timer_queue<list_index>;

} // namespace chronos::timers
