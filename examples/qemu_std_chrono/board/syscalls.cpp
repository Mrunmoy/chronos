// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Minimal newlib system calls for the MPS2 examples: console output on UART0, no files, no
// processes. Time is deliberately absent here: _gettimeofday comes from chronos::compat_newlib.

#include "board/board.hpp"

#include <cerrno>
#include <cstdint>
#include <sys/stat.h>

extern "C"
{

int _write(int fd, const char* buf, int len)
{
    if (fd != 1 && fd != 2)
    {
        errno = EBADF;
        return -1;
    }
    char chunk[2] = {'\0', '\0'};
    for (int i = 0; i < len; ++i)
    {
        chunk[0] = buf[i];
        board::console_write(chunk);
    }
    return len;
}

int _read(int, char*, int)
{
    errno = ENOSYS;
    return -1;
}

int _close(int)
{
    errno = EBADF;
    return -1;
}

int _lseek(int, int, int)
{
    errno = ESPIPE;
    return -1;
}

int _fstat(int, struct stat* st)
{
    st->st_mode = S_IFCHR;
    return 0;
}

int _isatty(int fd)
{
    return (fd >= 0 && fd <= 2) ? 1 : 0;
}

int _getpid()
{
    return 1;
}

int _kill(int, int)
{
    errno = ENOSYS;
    return -1;
}

[[noreturn]] void _exit(int code)
{
    board::console_write("board: _exit ");
    board::console_int(code);
    board::console_write("\n");
    for (;;)
    {
        asm volatile("wfi");
    }
}

} // extern "C"
