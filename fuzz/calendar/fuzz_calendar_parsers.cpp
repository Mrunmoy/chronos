// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// libFuzzer harness for every chronos::calendar text parser. Besides memory safety (ASan/UBSan)
// it checks properties: whatever parses must format, re-parse to the same value, and convert
// without crashing; the leap-file parser must produce a table whose conversions are consistent.

#include "chronos/calendar/default_leap_table.hpp"
#include "chronos/calendar/leap_file.hpp"
#include "chronos/calendar/rfc3339.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

using namespace chronos;
using namespace chronos::calendar;

namespace
{

void require(bool condition)
{
    if (!condition)
    {
        std::abort();
    }
}

void check_round_trip(const date_time& t, bool rfc_only)
{
    std::array<char, k_max_formatted_length> buf{};
    format_options o{};
    o.fraction_digits = 9;
    o.expanded_year = !rfc_only;
    o.allow_no_offset = !rfc_only;
    const result<std::size_t> n = format_rfc3339(buf, t, o);
    require(n.has_value());
    require(n.value() <= buf.size());
    const std::span<const char> out{buf.data(), n.value()};
    const result<date_time> back = rfc_only ? parse_rfc3339(out) : parse_iso8601(out);
    require(back.has_value());
    require(back.value().local == t.local);
    require(back.value().offset == t.offset);

    const leap_table table = default_leap_table();
    const result<posix_instant> p = to_posix(t);
    const result<utc_instant> u = to_utc(table, t);
    if (p && u)
    {
        // The UTC instant must name the same POSIX second unless it is a leap second.
        const result<posix_instant> q = table.to_posix(u.value(), leap_mapping::clamp);
        require(q.has_value());
        require(q.value() == p.value());
    }
    if (u)
    {
        const result<date_time> again = make_date_time(
            table, u.value(), t.offset.kind == offset_kind::none ? utc_offset{} : t.offset);
        if (t.offset.kind != offset_kind::none)
        {
            require(again.has_value());
            require(again.value().local == t.local);
        }
    }
}

bool understands_all(void*, const ixdtf_tag&) noexcept
{
    return true;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, std::size_t size)
{
    const std::span<const char> text{reinterpret_cast<const char*>(data), size};

    if (const result<date_time> r = parse_rfc3339(text, rfc3339_options{true, true}); r)
    {
        check_round_trip(r.value(), true);
    }
    std::array<ixdtf_tag, 3> tags{};
    ixdtf_suffix suffix{};
    suffix.storage = tags;
    ixdtf_options io{};
    io.allow_experimental_keys = (size % 2U) == 0U;
    io.understands_tag = (size % 3U) == 0U ? &understands_all : nullptr;
    if (const result<date_time> r = parse_ixdtf(text, suffix, io); r)
    {
        require(suffix.tag_count <= tags.size());
        for (std::size_t i = 0; i < suffix.tag_count; ++i)
        {
            const ixdtf_tag& t = tags[i];
            require(t.key.data() >= text.data() &&
                    t.key.data() + t.key.size() <= text.data() + text.size());
            require(t.value.data() >= text.data() &&
                    t.value.data() + t.value.size() <= text.data() + text.size());
        }
        check_round_trip(r.value(), true);
    }
    if (const result<date_time> r = parse_iso8601(text, iso8601_options{true, false}); r)
    {
        check_round_trip(r.value(), false);
    }
    if (const result<civil_date> d = parse_iso8601_date(text); d)
    {
        require(is_valid(d.value()));
    }

    std::array<leap_entry, 8> storage{};
    if (const result<leap_file> f =
            parse_leap_seconds_list(text, storage, leap_hash_policy::ignore);
        f)
    {
        const leap_table& t = f.value().table;
        for (const leap_entry& e : t.entries())
        {
            for (int64_t d = -2; d <= 1; ++d)
            {
                const result<utc_instant> u = t.to_utc(posix_instant{e.effective + d, 0});
                if (u)
                {
                    const result<posix_instant> p = t.to_posix(u.value(), leap_mapping::reject);
                    require(p.has_value() && p.value().seconds == e.effective + d);
                    const result<tai_instant> tai = t.to_tai(u.value());
                    if (tai)
                    {
                        require(t.to_utc(tai.value()).value() == u.value());
                    }
                }
            }
        }
    }
    return 0;
}
