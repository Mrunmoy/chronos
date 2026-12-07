// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Wire-format and text decoders on fixed valid inputs: NTP header encode/decode and structural
// packet parse, PTP message decode/encode, RFC 3339 parse and NMEA sentence parse. Each block
// is compiled only when its module is built (CHRONOS_BENCH_HAS_<MODULE>).

#include "bench_harness.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#if CHRONOS_BENCH_HAS_NTP
#include "chronos/ntp/packet.hpp"
#endif
#if CHRONOS_BENCH_HAS_PTP
#include "chronos/ptp/message.hpp"
#endif
#if CHRONOS_BENCH_HAS_CALENDAR
#include "chronos/calendar/rfc3339.hpp"
#endif
#if CHRONOS_BENCH_HAS_GNSS
#include "chronos/gnss/nmea.hpp"
#endif

using namespace chronos;

int main(int argc, char** argv)
{
    bench::runner r{argc, argv, "Protocol and text decoders"};

#if CHRONOS_BENCH_HAS_NTP
    {
        ntp::header h{};
        h.mode = ntp::mode::server;
        h.stratum = 2;
        h.poll = 6;
        h.precision = -20;
        h.reference_id = 0x7F000001U;
        std::array<uint8_t, 48> pkt{};
        if (ntp::encode_header(h, pkt) != errc::ok)
        {
            return 1;
        }
        r.run("ntp::encode_header", [&](unsigned long long i) {
            h.poll = static_cast<int8_t>(i & 7U);
            bench::do_not_optimize(ntp::encode_header(h, pkt));
        });
        r.run("ntp::decode_header (48 B)", [&](unsigned long long) {
            bench::do_not_optimize(ntp::decode_header(pkt).has_value());
        });
        r.run("ntp::parse_packet (48 B, no extensions)", [&](unsigned long long) {
            bench::do_not_optimize(ntp::parse_packet(pkt).has_value());
        });
    }
#endif

#if CHRONOS_BENCH_HAS_PTP
    {
        std::array<uint8_t, 128> sync{};
        std::array<uint8_t, 128> announce{};
        ptp::message m{};
        m.hdr.type = ptp::message_type::sync;
        m.hdr.sequence_id = 7;
        m.timestamp = ptp::ptp_timestamp{1'767'225'600, 123'456'789};
        const auto ns = ptp::encode(m, sync);
        m.hdr.type = ptp::message_type::announce;
        const auto na = ptp::encode(m, announce);
        if (!ns.has_value() || !na.has_value())
        {
            return 1;
        }
        const std::span<const uint8_t> sync_bytes{sync.data(), ns.value()};
        const std::span<const uint8_t> announce_bytes{announce.data(), na.value()};
        r.run("ptp::decode (Sync, 44 B)", [&](unsigned long long) {
            ptp::message out{};
            bench::do_not_optimize(ptp::decode(sync_bytes, out));
            bench::do_not_optimize(out.timestamp.nanoseconds);
        });
        r.run("ptp::decode (Announce, 64 B)", [&](unsigned long long) {
            ptp::message out{};
            bench::do_not_optimize(ptp::decode(announce_bytes, out));
            bench::do_not_optimize(out.announce.steps_removed);
        });
        m.hdr.type = ptp::message_type::sync;
        std::array<uint8_t, 128> out{};
        r.run("ptp::encode (Sync)", [&](unsigned long long i) {
            m.hdr.sequence_id = static_cast<uint16_t>(i);
            bench::do_not_optimize(ptp::encode(m, out).has_value());
        });
    }
#endif

#if CHRONOS_BENCH_HAS_CALENDAR
    {
        constexpr std::string_view text = "2026-12-07T09:41:27.123456789+05:30";
        r.run("calendar::parse_rfc3339 (ns fraction, offset)", [&](unsigned long long) {
            bench::do_not_optimize(
                calendar::parse_rfc3339(std::span<const char>{text.data(), text.size()}).has_value());
        });
    }
#endif

#if CHRONOS_BENCH_HAS_GNSS
    {
        constexpr std::string_view rmc =
            "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A";
        r.run("gnss::nmea::parse (RMC)", [&](unsigned long long) {
            bench::do_not_optimize(
                gnss::nmea::parse(std::span<const char>{rmc.data(), rmc.size()}).has_value());
        });
    }
#endif
    return 0;
}
