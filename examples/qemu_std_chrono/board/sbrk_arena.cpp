// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Heap for examples that use stdio (newlib-nano allocates the stdout buffer): a fixed static
// arena; growth beyond it fails with ENOMEM.

#include <cerrno>
#include <cstddef>
#include <cstdint>

namespace
{
constexpr size_t k_arena_bytes = 8 * 1024;
alignas(8) unsigned char g_arena[k_arena_bytes];
size_t g_used = 0;
volatile uint32_t g_sbrk_calls = 0;
} // namespace

extern "C" uint32_t board_sbrk_calls()
{
    return g_sbrk_calls;
}

extern "C" void* _sbrk(intptr_t increment)
{
    g_sbrk_calls = g_sbrk_calls + 1U;
    const auto inc = static_cast<size_t>(increment);
    if (increment < 0 || inc > k_arena_bytes - g_used)
    {
        errno = ENOMEM;
        return reinterpret_cast<void*>(-1); // NOLINT(performance-no-int-to-ptr)
    }
    void* p = &g_arena[g_used];
    g_used += inc;
    return p;
}
