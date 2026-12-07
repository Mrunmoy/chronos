// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timer_index_impl.hpp
/// @brief Member template definitions of the timer indices (library-private).

#pragma once

#include "chronos/timers/timer_index.hpp"

#include <bit>
#include <cstdint>

namespace chronos::timers
{
namespace
{

template <typename Slot>
[[nodiscard]] inline bool before(const Slot* s, uint32_t a, uint32_t b) noexcept
{
    return s[a].expires_ns < s[b].expires_ns ||
           (s[a].expires_ns == s[b].expires_ns && s[a].seq < s[b].seq);
}

[[nodiscard]] inline bool before(const heap_index::node& a, const heap_index::node& b) noexcept
{
    return a.key < b.key || (a.key == b.key && a.seq < b.seq);
}

// Order-preserving map of the signed deadline onto unsigned granules.
[[nodiscard]] inline uint64_t granule(int64_t key) noexcept
{
    return (static_cast<uint64_t>(key) ^ (uint64_t{1} << 63U)) >> wheel_index::k_granule_shift;
}

} // namespace

// ── heap_index ──────────────────────────────────────────────────

template <typename Slot>
void heap_index::sift_up(Slot* s, uint32_t pos, node entry) noexcept
{
    while (pos > 0U)
    {
        const uint32_t parent = (pos - 1U) / 2U;
        const node p = s[parent].idx;
        if (!before(entry, p))
        {
            break;
        }
        s[pos].idx.key = p.key;
        s[pos].idx.seq = p.seq;
        s[pos].idx.id = p.id;
        s[p.id].idx.pos = pos;
        pos = parent;
    }
    s[pos].idx.key = entry.key;
    s[pos].idx.seq = entry.seq;
    s[pos].idx.id = entry.id;
    s[entry.id].idx.pos = pos;
}

template <typename Slot>
void heap_index::sift_down(Slot* s, uint32_t pos, node entry) noexcept
{
    for (;;)
    {
        const uint32_t left = 2U * pos + 1U;
        if (left >= m_size)
        {
            break;
        }
        uint32_t child = left;
        const uint32_t right = left + 1U;
        if (right < m_size && before(s[right].idx, s[left].idx))
        {
            child = right;
        }
        const node c = s[child].idx;
        if (!before(c, entry))
        {
            break;
        }
        s[pos].idx.key = c.key;
        s[pos].idx.seq = c.seq;
        s[pos].idx.id = c.id;
        s[c.id].idx.pos = pos;
        pos = child;
    }
    s[pos].idx.key = entry.key;
    s[pos].idx.seq = entry.seq;
    s[pos].idx.id = entry.id;
    s[entry.id].idx.pos = pos;
}

template <typename Slot>
void heap_index::insert(Slot* s, uint32_t id) noexcept
{
    const uint32_t pos = m_size++;
    sift_up(s, pos, node{s[id].expires_ns, s[id].seq, id, 0U});
}

template <typename Slot>
void heap_index::remove(Slot* s, uint32_t id) noexcept
{
    const uint32_t pos = s[id].idx.pos;
    const uint32_t last = --m_size;
    if (pos == last)
    {
        return;
    }
    const node moved = s[last].idx;
    if (pos > 0U && before(moved, s[(pos - 1U) / 2U].idx))
    {
        sift_up(s, pos, moved);
    }
    else
    {
        sift_down(s, pos, moved);
    }
}

template <typename Slot>
uint32_t heap_index::min(Slot* s) noexcept
{
    return m_size == 0U ? k_none : s[0].idx.id;
}

template <typename Slot>
uint32_t heap_index::pop_min(Slot* s) noexcept
{
    const uint32_t id = min(s);
    if (id != k_none)
    {
        remove(s, id);
    }
    return id;
}

// ── wheel_index ─────────────────────────────────────────────────

inline wheel_index::wheel_index() noexcept
{
    m_heads.fill(k_none);
}

template <typename Slot>
void wheel_index::link(Slot* s, uint32_t id, uint16_t bucket) noexcept
{
    auto& n = s[id].idx;
    n.prev = k_none;
    n.next = m_heads[bucket];
    n.bucket = bucket;
    if (n.next != k_none)
    {
        s[n.next].idx.prev = id;
    }
    m_heads[bucket] = id;
    if (bucket != k_overdue)
    {
        m_occupied[bucket / k_buckets] |= uint64_t{1} << (bucket % k_buckets);
    }
    else
    {
        ++m_overdue;
    }
}

template <typename Slot>
void wheel_index::unlink(Slot* s, uint32_t id) noexcept
{
    const auto n = s[id].idx;
    if (n.prev != k_none)
    {
        s[n.prev].idx.next = n.next;
    }
    else
    {
        m_heads[n.bucket] = n.next;
    }
    if (n.next != k_none)
    {
        s[n.next].idx.prev = n.prev;
    }
    if (n.bucket == k_overdue)
    {
        --m_overdue;
    }
    else if (m_heads[n.bucket] == k_none)
    {
        m_occupied[n.bucket / k_buckets] &= ~(uint64_t{1} << (n.bucket % k_buckets));
    }
}

template <typename Slot>
void wheel_index::place(Slot* s, uint32_t id) noexcept
{
    const uint64_t g = granule(s[id].expires_ns);
    if (g < m_reference)
    {
        link(s, id, k_overdue);
        return;
    }
    const uint64_t diff = g ^ m_reference;
    const uint32_t level =
        diff == 0U ? 0U : static_cast<uint32_t>(63 - std::countl_zero(diff)) / k_level_bits;
    const auto digit = static_cast<uint32_t>((g >> (level * k_level_bits)) & (k_buckets - 1U));
    link(s, id, static_cast<uint16_t>(level * k_buckets + digit));
}

template <typename Slot>
uint32_t wheel_index::scan(Slot* s, uint32_t head) const noexcept
{
    uint32_t best = head;
    for (uint32_t cur = s[head].idx.next; cur != k_none; cur = s[cur].idx.next)
    {
        if (before(s, cur, best))
        {
            best = cur;
        }
    }
    return best;
}

inline uint16_t wheel_index::first_bucket() const noexcept
{
    for (uint32_t level = 0; level < k_levels; ++level)
    {
        if (m_occupied[level] != 0U)
        {
            return static_cast<uint16_t>(
                level * k_buckets + static_cast<uint32_t>(std::countr_zero(m_occupied[level])));
        }
    }
    return k_overdue;
}

template <typename Slot>
void wheel_index::rebuild(Slot* s, uint64_t reference) noexcept
{
    // Chain every queued timer through idx.next, then re-place them all.
    uint32_t chain = k_none;
    for (uint32_t b = 0; b < m_heads.size(); ++b)
    {
        uint32_t cur = m_heads[b];
        while (cur != k_none)
        {
            const uint32_t next = s[cur].idx.next;
            s[cur].idx.next = chain;
            chain = cur;
            cur = next;
        }
    }
    m_heads.fill(k_none);
    m_occupied.fill(0U);
    m_overdue = 0;
    m_reference = reference;
    while (chain != k_none)
    {
        const uint32_t next = s[chain].idx.next;
        place(s, chain);
        chain = next;
    }
}

template <typename Slot>
void wheel_index::insert(Slot* s, uint32_t id) noexcept
{
    const uint64_t g = granule(s[id].expires_ns);
    if (m_size == 0U)
    {
        m_reference = g;
    }
    else if (g < m_reference && m_overdue >= k_overdue_limit)
    {
        uint64_t lowest = g;
        for (uint32_t cur = m_heads[k_overdue]; cur != k_none; cur = s[cur].idx.next)
        {
            const uint64_t c = granule(s[cur].expires_ns);
            lowest = c < lowest ? c : lowest;
        }
        const uint64_t gap = m_reference - lowest;
        rebuild(s, lowest > gap ? lowest - gap : 0U);
    }
    place(s, id);
    ++m_size;
    if (m_cached_min != k_none && before(s, id, m_cached_min))
    {
        m_cached_min = id;
    }
}

template <typename Slot>
void wheel_index::remove(Slot* s, uint32_t id) noexcept
{
    unlink(s, id);
    --m_size;
    if (id == m_cached_min)
    {
        m_cached_min = k_none;
    }
}

template <typename Slot>
uint32_t wheel_index::min(Slot* s) noexcept
{
    if (m_size == 0U)
    {
        return k_none;
    }
    if (m_cached_min == k_none)
    {
        const uint32_t overdue = m_heads[k_overdue];
        m_cached_min = scan(s, overdue != k_none ? overdue : m_heads[first_bucket()]);
    }
    return m_cached_min;
}

template <typename Slot>
uint32_t wheel_index::pop_min(Slot* s) noexcept
{
    const uint32_t id = min(s);
    if (id == k_none)
    {
        return k_none;
    }
    const uint16_t bucket = s[id].idx.bucket;
    if (bucket != k_overdue)
    {
        // Everything else on this level is later and every lower level is empty, so moving the
        // reference to this granule only changes the placement of this bucket's members.
        m_reference = granule(s[id].expires_ns);
        if (bucket >= k_buckets)
        {
            uint32_t cur = m_heads[bucket];
            m_heads[bucket] = k_none;
            m_occupied[bucket / k_buckets] &= ~(uint64_t{1} << (bucket % k_buckets));
            while (cur != k_none)
            {
                const uint32_t next = s[cur].idx.next;
                place(s, cur);
                cur = next;
            }
        }
    }
    remove(s, id);
    return id;
}

// ── list_index ──────────────────────────────────────────────────

template <typename Slot>
void list_index::insert(Slot* s, uint32_t id) noexcept
{
    uint32_t after = m_tail;
    while (after != k_none && before(s, id, after))
    {
        after = s[after].idx.prev;
    }
    auto& n = s[id].idx;
    n.prev = after;
    n.next = (after == k_none) ? m_head : s[after].idx.next;
    if (n.next != k_none)
    {
        s[n.next].idx.prev = id;
    }
    else
    {
        m_tail = id;
    }
    if (after != k_none)
    {
        s[after].idx.next = id;
    }
    else
    {
        m_head = id;
    }
    ++m_size;
}

template <typename Slot>
void list_index::remove(Slot* s, uint32_t id) noexcept
{
    const auto n = s[id].idx;
    if (n.prev != k_none)
    {
        s[n.prev].idx.next = n.next;
    }
    else
    {
        m_head = n.next;
    }
    if (n.next != k_none)
    {
        s[n.next].idx.prev = n.prev;
    }
    else
    {
        m_tail = n.prev;
    }
    --m_size;
}

template <typename Slot>
uint32_t list_index::min(Slot*) noexcept
{
    return m_head;
}

template <typename Slot>
uint32_t list_index::pop_min(Slot* s) noexcept
{
    const uint32_t id = m_head;
    if (id != k_none)
    {
        remove(s, id);
    }
    return id;
}

} // namespace chronos::timers
