/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

/** @file board_c.h
 *  @brief C view of the MPS2 board console and test controls (see board.hpp). */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void board_console_write(const char* text);
void board_console_int(long long value);
/** @return chronos::errc as int (0 = ok). */
int board_set_realtime_ns(long long unix_ns);
int board_step_realtime_ns(long long delta_ns);
/** @return stack high-water mark in bytes. */
unsigned board_stack_used_bytes(void);

#ifdef __cplusplus
}
#endif
