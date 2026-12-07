// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timer_index.hpp
/// @brief Ordering structures behind basic_timer_queue (binary heap, timing wheel, sorted list).
///
/// Each index orders armed timers by (expiry nanoseconds, enqueue sequence), so equal deadlines
/// dispatch in arming order whatever index is used. All three give exact ordering: the wheel
/// does not round deadlines to its buckets. Per-timer index state lives inside the caller-owned
/// timer slots, so no index needs storage of its own beyond a fixed-size header.
///
/// | Index        | insert       | cancel       | next deadline       | pop expired          |
/// |--------------|--------------|--------------|---------------------|----------------------|
/// | heap_index   | O(log n)     | O(log n)     | O(1)                | O(log n)             |
/// | wheel_index  | O(1) *       | O(1)         | O(bucket) (cached)  | O(bucket)            |
/// | list_index   | O(n)         | O(1)         | O(1)                | O(1)                 |
///
/// (*) amortised; an insert below the wheel's reference can trigger an O(n) rebuild.
///
/// The default (timer_queue) is heap_index, chosen with src/timers/bench (GCC 13 -O2, x86-64
/// host, ns/op): the wheel is faster to arm and cancel (about 10 vs 18 ns at 4096 timers) and in
/// steady churn up to a few thousand timers, but its next-deadline scan degrades with bucket
/// occupancy (churn at 65536: 233 vs 127 ns) and is quadratic when many timers share a granule
/// (4096 equal deadlines: 6.7 us vs 82 ns per pop). The heap is O(log n) in every case, which
/// is what a bounded embedded component needs. The list wins only below about 16 timers.
/// The indices are a closed set: basic_timer_queue is explicitly instantiated for each of them in
/// the library, and their member templates are defined only there.

#pragma once

#include <array>
#include <cstdint>

namespace chronos::timers
{

/// @brief Bounded binary min-heap. The heap array is distributed across the slots: slot i holds
///        heap position i (key copy plus owning slot), so comparisons touch one slot each.
class heap_index
{
public:
    struct node
    {
        int64_t key{0};  ///< Expiry of the timer at heap position == this slot's index.
        uint64_t seq{0}; ///< Its enqueue sequence.
        uint32_t id{0};  ///< Slot that owns heap position == this slot's index.
        uint32_t pos{0}; ///< Heap position of this slot's timer while queued.
    };

    static constexpr uint32_t k_none = UINT32_MAX;

    template <typename Slot>
    void insert(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    void remove(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    [[nodiscard]] uint32_t min(Slot* slots) noexcept;
    template <typename Slot>
    [[nodiscard]] uint32_t pop_min(Slot* slots) noexcept;

    [[nodiscard]] uint32_t size() const noexcept
    {
        return m_size;
    }

private:
    template <typename Slot>
    void sift_up(Slot* slots, uint32_t pos, node entry) noexcept;
    template <typename Slot>
    void sift_down(Slot* slots, uint32_t pos, node entry) noexcept;

    uint32_t m_size{0};
};

/// @brief Hierarchical timing wheel (64 buckets per level, 1.024 us level-0 granule, 9 levels
///        spanning the whole int64 range) with exact ordering.
///
/// Placement hashes the absolute deadline against the wheel's reference granule: a timer goes
/// to the level of the highest 6-bit digit in which its granule differs from the reference, so
/// every timer on level L expires after every timer on levels below L. The reference only
/// advances to the deadline being popped, which redistributes exactly one bucket (no per-granule
/// cascading, so idle gaps of any length cost nothing). The minimum is found from the occupancy
/// bitmaps plus a scan of one bucket and cached until it is removed.
///
/// Deadlines below the reference (already late, or moved earlier by a realtime step) go to a
/// small unsorted overdue list; when more than k_overdue_limit accumulate, the wheel is rebuilt
/// around a reference lowered by twice the distance to the new deadline (O(n) per rebuild,
/// O(log range) rebuilds for a monotonically decreasing insert sequence).
class wheel_index
{
public:
    static constexpr uint32_t k_none = UINT32_MAX;
    static constexpr uint32_t k_granule_shift = 10U;
    static constexpr uint32_t k_level_bits = 6U;
    static constexpr uint32_t k_buckets = 1U << k_level_bits;
    static constexpr uint32_t k_levels = (64U - k_granule_shift + k_level_bits - 1U) / k_level_bits;

    struct node
    {
        uint32_t prev{k_none};
        uint32_t next{k_none};
        uint16_t bucket{0}; ///< level * k_buckets + bucket, or k_overdue.
    };

    wheel_index() noexcept;

    template <typename Slot>
    void insert(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    void remove(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    [[nodiscard]] uint32_t min(Slot* slots) noexcept;
    template <typename Slot>
    [[nodiscard]] uint32_t pop_min(Slot* slots) noexcept;

    [[nodiscard]] uint32_t size() const noexcept
    {
        return m_size;
    }

private:
    static constexpr uint16_t k_overdue = static_cast<uint16_t>(k_levels * k_buckets);
    static constexpr uint32_t k_overdue_limit = 8U;

    template <typename Slot>
    void place(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    void link(Slot* slots, uint32_t id, uint16_t bucket) noexcept;
    template <typename Slot>
    void unlink(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    [[nodiscard]] uint32_t scan(Slot* slots, uint32_t head) const noexcept;
    [[nodiscard]] uint16_t first_bucket() const noexcept;
    template <typename Slot>
    void rebuild(Slot* slots, uint64_t reference) noexcept;

    std::array<uint32_t, k_levels * k_buckets + 1U> m_heads{};
    std::array<uint64_t, k_levels> m_occupied{};
    uint64_t m_reference{0}; ///< Granule all wheel placements are relative to.
    uint32_t m_size{0};
    uint32_t m_overdue{0};
    uint32_t m_cached_min{k_none};
};

/// @brief Sorted doubly linked list; the cheapest choice for a handful of timers.
class list_index
{
public:
    static constexpr uint32_t k_none = UINT32_MAX;

    struct node
    {
        uint32_t prev{k_none};
        uint32_t next{k_none};
    };

    template <typename Slot>
    void insert(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    void remove(Slot* slots, uint32_t id) noexcept;
    template <typename Slot>
    [[nodiscard]] uint32_t min(Slot* slots) noexcept;
    template <typename Slot>
    [[nodiscard]] uint32_t pop_min(Slot* slots) noexcept;

    [[nodiscard]] uint32_t size() const noexcept
    {
        return m_size;
    }

private:
    uint32_t m_head{k_none};
    uint32_t m_tail{k_none};
    uint32_t m_size{0};
};

} // namespace chronos::timers
