// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// NTS-KE record append/parse over buffers (TLS provided by integrator).

#include <chronos/ntp/nts_ke.hpp>

#include <array>
#include <cstdio>
#include <cstdint>

int main()
{
    std::array<std::uint8_t, 64> buf{};
    std::size_t len = 0;
    const std::uint8_t body[] = {0x00, 0x0F}; // AEAD id placeholder
    if (chronos::ntp::nts_ke_append_record(buf, len, true, chronos::ntp::k_nts_ke_aead_algo,
                                           body) != chronos::errc::ok)
    {
        std::printf("nts_injected: FAIL append\n");
        return 1;
    }
    std::size_t off = 0;
    const auto rec = chronos::ntp::nts_ke_parse_record(
        std::span<const std::uint8_t>{buf.data(), len}, off);
    const bool ok = rec && rec.value().type == chronos::ntp::k_nts_ke_aead_algo &&
                    rec.value().critical;
    std::printf("nts_injected: len=%zu type=%u\n", len,
                ok ? rec.value().type : 0U);
    std::printf("nts_injected: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
