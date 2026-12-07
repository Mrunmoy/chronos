// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/engine.hpp"

#include <cstdio>
#include <cstdlib>
#include <utility>

namespace chronos::sim
{

void fatal(const char* message) noexcept
{
    std::fprintf(stderr, "chronos::sim fatal: %s\n", message);
    std::fflush(stderr);
    std::abort();
}

engine::engine(true_time start) noexcept
    : m_now(start)
{
}

void engine::insert(event_id id, true_time at, int priority, nanoseconds period, callback fn)
{
    const key k{at.time_since_epoch().count(), priority, m_sequence++};
    m_queue.emplace(k, entry{id, period, std::move(fn)});
    m_index[id] = k;
}

event_id engine::schedule_at(true_time at, callback fn, int priority)
{
    if (at < m_now)
    {
        fatal("engine::schedule_at: time is in the past");
    }
    const event_id id = m_next_id++;
    insert(id, at, priority, nanoseconds{0}, std::move(fn));
    return id;
}

event_id engine::schedule_after(nanoseconds delay, callback fn, int priority)
{
    if (delay < nanoseconds{0})
    {
        fatal("engine::schedule_after: negative delay");
    }
    return schedule_at(m_now + delay, std::move(fn), priority);
}

event_id engine::schedule_periodic(true_time first, nanoseconds period, callback fn, int priority)
{
    if (period <= nanoseconds{0})
    {
        fatal("engine::schedule_periodic: period must be positive");
    }
    if (first < m_now)
    {
        fatal("engine::schedule_periodic: first time is in the past");
    }
    const event_id id = m_next_id++;
    insert(id, first, priority, period, std::move(fn));
    return id;
}

bool engine::cancel(event_id id) noexcept
{
    if (id != 0 && id == m_running && !m_running_cancelled)
    {
        m_running_cancelled = true;
        return true;
    }
    const auto it = m_index.find(id);
    if (it == m_index.end())
    {
        return false;
    }
    m_queue.erase(it->second);
    m_index.erase(it);
    return true;
}

bool engine::pending(event_id id) const noexcept
{
    return m_index.find(id) != m_index.end() ||
           (id != 0 && id == m_running && !m_running_cancelled);
}

true_time engine::next_event_time() const noexcept
{
    if (m_queue.empty())
    {
        return true_time::max();
    }
    return true_time{nanoseconds{m_queue.begin()->first.time_ns}};
}

bool engine::step()
{
    if (m_queue.empty())
    {
        return false;
    }
    auto node = m_queue.extract(m_queue.begin());
    const key k = node.key();
    entry e = std::move(node.mapped());
    m_index.erase(e.id);
    m_now = true_time{nanoseconds{k.time_ns}};
    m_running = e.id;
    m_running_cancelled = false;
    ++m_events_run;
    e.fn();
    const bool reschedule = e.period > nanoseconds{0} && !m_running_cancelled;
    m_running = 0;
    m_running_cancelled = false;
    if (reschedule)
    {
        insert(e.id, m_now + e.period, k.priority, e.period, std::move(e.fn));
    }
    return true;
}

std::size_t engine::run_until(true_time until)
{
    m_stop = false;
    std::size_t count = 0;
    while (!m_queue.empty() && m_queue.begin()->first.time_ns <= until.time_since_epoch().count())
    {
        step();
        ++count;
        if (m_stop)
        {
            m_stop = false;
            return count;
        }
    }
    if (until > m_now)
    {
        m_now = until;
    }
    return count;
}

std::size_t engine::run_for(nanoseconds duration)
{
    return run_until(m_now + duration);
}

std::size_t engine::run_all(std::size_t max_events)
{
    m_stop = false;
    std::size_t count = 0;
    while (count < max_events && step())
    {
        ++count;
        if (m_stop)
        {
            m_stop = false;
            break;
        }
    }
    return count;
}

} // namespace chronos::sim
