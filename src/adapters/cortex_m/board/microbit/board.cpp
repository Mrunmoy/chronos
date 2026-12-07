// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/board/microbit/board.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace chronos::board::microbit
{
namespace
{

volatile uint32_t& reg(uintptr_t address) noexcept
{
    return *reinterpret_cast<volatile uint32_t*>(address);
}

constexpr uintptr_t k_uart = 0x4000'2000U;
constexpr uintptr_t k_timer0 = 0x4000'8000U;

void put(char c) noexcept
{
    reg(k_uart + 0x11CU) = 0U; // EVENTS_TXDRDY
    reg(k_uart + 0x51CU) = static_cast<uint8_t>(c); // TXD
    while (reg(k_uart + 0x11CU) == 0U)
    {
    }
}

} // namespace

void uart_init() noexcept
{
    reg(k_uart + 0x500U) = 4U;           // ENABLE
    reg(k_uart + 0x50CU) = 24U;          // PSELTXD (micro:bit TX pin)
    reg(k_uart + 0x524U) = 0x01D7'E000U; // BAUDRATE 115200
    reg(k_uart + 0x008U) = 1U;           // TASKS_STARTTX
}

void uart_write(const char* text) noexcept
{
    for (; *text != '\0'; ++text)
    {
        if (*text == '\n')
        {
            put('\r');
        }
        put(*text);
    }
}

void uart_write_i64(int64_t value) noexcept
{
    std::array<char, 22> buf{};
    std::size_t i = buf.size() - 1U;
    const bool negative = value < 0;
    uint64_t v = negative ? static_cast<uint64_t>(-(value + 1)) + 1U : static_cast<uint64_t>(value);
    do
    {
        buf[--i] = static_cast<char>('0' + static_cast<int>(v % 10U));
        v /= 10U;
    } while (v != 0U && i > 1U);
    if (negative)
    {
        buf[--i] = '-';
    }
    uart_write(&buf[i]);
}

void exit(int status) noexcept
{
    const uint32_t reason = (status == 0) ? 0x20026U : 0x20023U;
    const uint32_t op = 0x18U;
    __asm volatile("mov r0, %0\n\tmov r1, %1\n\tbkpt 0xAB" : : "r"(op), "r"(reason) : "r0", "r1", "memory");
    for (;;)
    {
    }
}

void reference_start() noexcept
{
    reg(k_timer0 + 0x504U) = 0U; // MODE timer
    reg(k_timer0 + 0x508U) = 3U; // BITMODE 32
    reg(k_timer0 + 0x510U) = 0U; // PRESCALER 16 MHz
    reg(k_timer0 + 0x00CU) = 1U; // TASKS_CLEAR
    reg(k_timer0 + 0x000U) = 1U; // TASKS_START
}

uint32_t reference_count() noexcept
{
    reg(k_timer0 + 0x040U) = 1U; // TASKS_CAPTURE[0]
    return reg(k_timer0 + 0x540U); // CC[0]
}

} // namespace chronos::board::microbit

extern "C" void chronos_board_init() noexcept
{
    chronos::board::microbit::uart_init();
}

extern "C" void chronos_board_exit(int status) noexcept
{
    chronos::board::microbit::exit(status);
}

extern "C" void chronos_board_fault() noexcept
{
    chronos::board::microbit::uart_write("\nCHRONOS-QEMU FAIL: unexpected exception\n");
    chronos::board::microbit::exit(1);
}
