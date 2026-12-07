// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Instantiations of the compat header templates for the allocation/exception/RTTI audit.
// Included from the generated probe when chronos::compat is enabled.

#if defined(CHRONOS_COMPAT_HAS_TIMERS)
#include "chronos/compat/posix_timer_pool.hpp"

template class chronos::compat::static_posix_timer_pool<4>;
#endif
