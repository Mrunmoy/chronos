// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Explicit instantiations of header templates so their code is emitted into the probe object
// and audited. Extend when a module adds public templates.

#include "chronos/core/seqlock.hpp"

namespace chronos_probe
{
struct wide_state
{
    unsigned long long words[9];
    bool flag;
};
} // namespace chronos_probe

template class chronos::core::seqlock<chronos_probe::wide_state>;
template class chronos::result<long long>;
template class chronos::result<chronos::nanoseconds>;
