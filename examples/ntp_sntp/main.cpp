// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// NTP header encode/decode (no UDP).

#include <chronos/ntp/packet.hpp>

#include <array>
#include <cstdio>

int main()
{
    chronos::ntp::header h{};
    h.leap = chronos::leap_indicator::none;
    h.version = chronos::ntp::k_version;
    h.mode = chronos::ntp::mode::client;
    h.stratum = 1;
    h.poll = 6;
    h.precision = -20;
    std::array<std::uint8_t, chronos::ntp::k_header_size> buf{};
    if (chronos::ntp::encode_header(h, buf) != chronos::errc::ok)
    {
        std::printf("ntp_sntp: FAIL encode\n");
        return 1;
    }
    const auto q = chronos::ntp::decode_header(buf);
    const bool ok = q && q.value().stratum == 1 && q.value().poll == 6 &&
                    q.value().mode == chronos::ntp::mode::client;
    std::printf("ntp_sntp: stratum=%u poll=%d\n", ok ? q.value().stratum : 0,
                ok ? static_cast<int>(q.value().poll) : 0);
    std::printf("ntp_sntp: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
