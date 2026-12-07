// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file seqlock.hpp
/// @brief Single-writer sequence lock for publishing trivially copyable state to lock-free
///        readers, including on 32-bit cores where 64-bit loads and stores are not atomic.
///
/// The payload is stored as relaxed atomic machine words (32-bit on 32-bit cores), so concurrent reads are data-race-free
/// in the C++ memory model (and ThreadSanitizer-clean) while compiling to plain loads/stores on
/// Cortex-M0 and above. Writers must be serialised externally.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace chronos::core
{

/// @brief Sequence-locked container for a trivially copyable @p T.
///
/// @warning Single-core rule: a reader must never preempt the writer while a write is in
///          progress (for example an ISR reading state that a thread is updating). In that
///          configuration the reader would observe an odd sequence until the writer resumes,
///          which never happens. Use @ref try_read with a bounded attempt count from such
///          contexts, or perform writes with the preempting interrupt masked.
template <typename T>
class seqlock
{
public:
    static_assert(std::is_trivially_copyable_v<T>, "seqlock payload must be trivially copyable");

    /// Payload word: 64-bit where 64-bit atomics are lock-free and native, else 32-bit.
    using word = std::conditional_t<(sizeof(void*) >= 8U) && std::atomic<uint64_t>::is_always_lock_free,
                                    uint64_t, uint32_t>;
    static constexpr size_t k_words = (sizeof(T) + sizeof(word) - 1U) / sizeof(word);

    // ── construction ────────────────────────────────────────────

    constexpr seqlock() noexcept = default;

    explicit seqlock(const T& initial) noexcept
    {
        store_words(initial);
    }

    seqlock(const seqlock&) = delete;
    seqlock& operator=(const seqlock&) = delete;

    // ── writer (externally serialised) ──────────────────────────

    /// @brief Publish @p value. Callers must serialise writers.
    void write(const T& value) noexcept
    {
        write_begin();
        write_end(value);
    }

    /// @brief Open a write section: readers that start now retry until write_end().
    ///
    /// The full fence orders the odd sequence before anything the writer reads next. Writers
    /// that sample an external source (a hardware counter) to compute the new payload must do
    /// so after write_begin(): otherwise a reader can validate the old payload with a source
    /// value newer than the one the writer used, and observe time moving backwards once the
    /// new payload is published.
    void write_begin() noexcept
    {
        const uint32_t s = m_seq.load(std::memory_order_relaxed);
        m_seq.store(s + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
    }

    /// @brief Store @p value and close the section opened by write_begin().
    void write_end(const T& value) noexcept
    {
        std::atomic_thread_fence(std::memory_order_release);
        store_words(value);
        m_seq.store(m_seq.load(std::memory_order_relaxed) + 1U, std::memory_order_release);
    }

    // ── readers (lock-free, wait-free when no writer is active) ─

    /// @brief Begin a read section; returns the sequence to pass to @ref read_valid.
    ///        Spins only while the sequence is odd.
    [[nodiscard]] uint32_t read_begin() const noexcept
    {
        uint32_t s = m_seq.load(std::memory_order_acquire);
        while ((s & 1U) != 0U)
        {
            s = m_seq.load(std::memory_order_acquire);
        }
        return s;
    }

    /// @brief Copy the payload. Only meaningful between read_begin and a successful read_valid.
    [[nodiscard]] T load() const noexcept
    {
        std::array<word, k_words> words{};
        for (size_t i = 0; i < k_words; ++i)
        {
            words[i] = m_words[i].load(std::memory_order_relaxed);
        }
        T out;
        std::memcpy(static_cast<void*>(&out), words.data(), sizeof(T));
        return out;
    }

    /// @brief Return true when no write overlapped the section started with @p begin.
    [[nodiscard]] bool read_valid(uint32_t begin) const noexcept
    {
        std::atomic_thread_fence(std::memory_order_acquire);
        return m_seq.load(std::memory_order_relaxed) == begin;
    }

    /// @brief Read a consistent snapshot (retries until consistent).
    [[nodiscard]] T read() const noexcept
    {
        for (;;)
        {
            const uint32_t s = read_begin();
            const T v = load();
            if (read_valid(s))
            {
                return v;
            }
        }
    }

    /// @brief Bounded read for contexts that may preempt the writer.
    /// @return true and fills @p out on success; false after @p attempts inconsistent reads.
    [[nodiscard]] bool try_read(T& out, uint32_t attempts) const noexcept
    {
        for (uint32_t i = 0; i < attempts; ++i)
        {
            const uint32_t s = m_seq.load(std::memory_order_acquire);
            if ((s & 1U) != 0U)
            {
                continue;
            }
            const T v = load();
            if (read_valid(s))
            {
                out = v;
                return true;
            }
        }
        return false;
    }

    /// @brief Current sequence value (even when idle); exposed for diagnostics and tests.
    [[nodiscard]] uint32_t sequence() const noexcept
    {
        return m_seq.load(std::memory_order_acquire);
    }

private:
    void store_words(const T& value) noexcept
    {
        std::array<word, k_words> words{};
        std::memcpy(words.data(), &value, sizeof(T));
        for (size_t i = 0; i < k_words; ++i)
        {
            m_words[i].store(words[i], std::memory_order_relaxed);
        }
    }

    std::atomic<uint32_t> m_seq{0};
    std::array<std::atomic<word>, k_words> m_words{};
};

} // namespace chronos::core
