// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Instantiations of the NTP header templates for the allocation/exception/RTTI audit.
// Included from the generated probe when chronos::ntp is enabled. (chronos::ptp and
// chronos::gnss have no public templates; their code is audited through their archives.)

#include "chronos/ntp/ntp_client.hpp"
#include "chronos/ntp/server.hpp"
#include "chronos/ntp/sntp_client.hpp"

template class chronos::ntp::basic_sntp_client<>;
template class chronos::ntp::ntp_client<4>;
template class chronos::ntp::ntp_server<16>;
