// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Feeds arbitrary bytes through the production framer, parser and NMEA time-label converter,
// and the raw input directly to the parser. Asserts the documented bounds.

#include "chronos/gnss/nmea.hpp"
#include "chronos/gnss/nmea_time.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace
{

void check(bool ok)
{
    if (!ok)
    {
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    using namespace chronos;
    const auto* text = reinterpret_cast<const char*>(data);

    const result<gnss::nmea::sentence> direct = gnss::nmea::parse({text, size});
    if (direct.has_value())
    {
        check(size <= gnss::nmea::k_max_text);
    }

    gnss::nmea_time_config cfg;
    cfg.carrier = (size % 2U == 0U) ? gnss::nmea::sentence_type::rmc
                                    : gnss::nmea::sentence_type::zda;
    gnss::nmea_time_source src(cfg);
    for (size_t i = 0; i < size; ++i)
    {
        const monotonic_time t{nanoseconds{static_cast<int64_t>(i) * 1'000'000}};
        const result<gnss::time_message> m = src.push(text[i], t);
        check(src.framing().sentence_text().size() <= gnss::nmea::k_max_text);
        if (m.has_value())
        {
            check(m.value().received <= t);
            check(m.value().validity <= gnss::fix_validity::valid);
        }
    }
    return 0;
}
