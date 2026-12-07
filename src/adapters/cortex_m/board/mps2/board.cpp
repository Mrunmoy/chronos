// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/board/mps2/board.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace chronos::board::mps2
{
namespace
{

volatile uint32_t& reg(uintptr_t address) noexcept
{
    return *reinterpret_cast<volatile uint32_t*>(address);
}

// CMSDK APB UART (DDI 0479C): DATA 0x00, STATE 0x04 (bit 0 TX full), CTRL 0x08 (bit 0 TX
// enable), BAUDDIV 0x10 (>= 16).
constexpr uintptr_t k_uart_data = 0x00U;
constexpr uintptr_t k_uart_state = 0x04U;
constexpr uintptr_t k_uart_ctrl = 0x08U;
constexpr uintptr_t k_uart_bauddiv = 0x10U;

void put(char c) noexcept
{
    while ((reg(k_uart0_base + k_uart_state) & 1U) != 0U)
    {
    }
    reg(k_uart0_base + k_uart_data) = static_cast<uint8_t>(c);
}

} // namespace

void uart_init() noexcept
{
    reg(k_uart0_base + k_uart_bauddiv) = 16U;
    reg(k_uart0_base + k_uart_ctrl) = 1U;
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

void uart_write_u64(uint64_t value) noexcept
{
    std::array<char, 21> buf{};
    std::size_t i = buf.size() - 1U;
    buf[i] = '\0';
    do
    {
        buf[--i] = static_cast<char>('0' + static_cast<int>(value % 10U));
        value /= 10U;
    } while (value != 0U && i > 0U);
    uart_write(&buf[i]);
}

void uart_write_i64(int64_t value) noexcept
{
    if (value < 0)
    {
        put('-');
        uart_write_u64(static_cast<uint64_t>(-(value + 1)) + 1U);
        return;
    }
    uart_write_u64(static_cast<uint64_t>(value));
}

void exit(int status) noexcept
{
    // Semihosting SYS_EXIT (0x18) with ADP_Stopped_ApplicationExit (0x20026) or
    // ADP_Stopped_RunTimeErrorUnknown (0x20023); QEMU maps these to exit status 0 / 1.
    const uint32_t reason = (status == 0) ? 0x20026U : 0x20023U;
    const uint32_t op = 0x18U;
    __asm volatile("mov r0, %0\n\tmov r1, %1\n\tbkpt 0xAB" : : "r"(op), "r"(reason) : "r0", "r1", "memory");
    for (;;)
    {
    }
}

// CMSDK APB timer: CTRL 0x00 (bit 0 enable), VALUE 0x04, RELOAD 0x08.
void free_running_timer::start() const noexcept
{
    reg(m_base + 0x00U) = 0U;
    reg(m_base + 0x08U) = 0xFFFF'FFFFU;
    reg(m_base + 0x04U) = 0xFFFF'FFFFU;
    reg(m_base + 0x00U) = 1U;
}

uint32_t free_running_timer::count() const noexcept
{
    return 0xFFFF'FFFFU - reg(m_base + 0x04U);
}

} // namespace chronos::board::mps2

// C entry points used by startup.c.
extern "C" void chronos_board_init() noexcept
{
    chronos::board::mps2::uart_init();
}

extern "C" void chronos_board_exit(int status) noexcept
{
    chronos::board::mps2::exit(status);
}

extern "C" void chronos_board_fault() noexcept
{
    chronos::board::mps2::uart_write("\nCHRONOS-QEMU FAIL: unexpected exception\n");
    chronos::board::mps2::exit(1);
}
