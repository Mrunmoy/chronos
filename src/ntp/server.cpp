// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy

#include "chronos/ntp/server.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/ntp/on_wire.hpp"
#include "chronos/sync/observation.hpp"

namespace chronos::ntp
{
namespace
{

int8_t clamp_poll(int8_t p) noexcept
{
    return (p < k_min_poll) ? k_min_poll : ((p > k_max_poll) ? k_max_poll : p);
}

} // namespace

monotonic_time server_receive_time(const core::clock_reader& clock,
                                   const sync::transport_timestamp& ts) noexcept
{
    return (ts.kind == sync::timestamp_kind::software) ? monotonic_time{ts.value}
                                                       : clock.monotonic_now();
}

bool server_engine::synchronised(const clock_quality& q) const noexcept
{
    const bool state_ok = q.state == sync_state::synchronised ||
                          q.state == sync_state::degraded || q.state == sync_state::holdover;
    return state_ok && q.leap != leap_indicator::unknown && q.max_error != sync::k_unknown_error &&
           m_info.stratum >= 1U && m_info.stratum < k_max_stratum;
}

void server_engine::clear_rate_table() noexcept
{
    for (rate_entry& e : m_table)
    {
        e = rate_entry{};
    }
}

server_engine::verdict server_engine::rate_check(const sync::endpoint& from,
                                                 monotonic_time now) noexcept
{
    if (!m_options.rate.enabled || m_table.empty())
    {
        return verdict::allow;
    }
    rate_entry* slot = nullptr;
    rate_entry* oldest = nullptr;
    for (rate_entry& e : m_table)
    {
        if (e.used && e.source == from)
        {
            slot = &e;
            break;
        }
        if (!e.used)
        {
            if (oldest == nullptr || oldest->used)
            {
                oldest = &e;
            }
        }
        else if (oldest == nullptr || (oldest->used && e.last < oldest->last))
        {
            oldest = &e;
        }
    }
    if (slot == nullptr)
    {
        if (oldest == nullptr)
        {
            return verdict::allow; // unreachable: the table is non-empty
        }
        slot = oldest;
        if (slot->used)
        {
            ++m_stats.evictions;
        }
        *slot = rate_entry{};
        slot->used = true;
        slot->source = from;
        slot->last = now;
    }

    const nanoseconds mean = m_options.rate.mean_interval;
    const nanoseconds elapsed = (now > slot->last) ? (now - slot->last) : nanoseconds{0};
    nanoseconds score = slot->score - elapsed;
    if (score < nanoseconds{0})
    {
        score = nanoseconds{0};
    }
    int64_t limit_ns = 0;
    if (core::mul_overflows(mean.count(), static_cast<int64_t>(m_options.rate.burst), limit_ns))
    {
        limit_ns = INT64_MAX;
    }
    const nanoseconds limit{limit_ns};
    score = core::saturating_add(score, mean);
    const nanoseconds ceiling = core::saturating_add(limit, mean);
    slot->score = (score > ceiling) ? ceiling : score;
    slot->last = now;
    if (score <= limit)
    {
        return verdict::allow;
    }
    ++m_stats.rate_limited;
    if (!slot->kod_sent || (now - slot->last_kod) >= m_options.rate.kod_interval)
    {
        slot->kod_sent = true;
        slot->last_kod = now;
        return verdict::kod;
    }
    return verdict::drop;
}

size_t server_engine::handle(const sync::endpoint& from, std::span<const uint8_t> request,
                             monotonic_time rx, std::span<uint8_t> reply) noexcept
{
    ++m_stats.received;
    const result<packet_view> parsed = parse_packet(request, m_options.limits);
    if (!parsed)
    {
        ++m_stats.dropped;
        return 0;
    }
    const packet_view& pkt = parsed.value();
    const header& req = pkt.hdr;
    if (req.mode != mode::client || req.version < 1U || req.version > k_version ||
        pkt.mac.is_crypto_nak() || reply.size() < k_header_size + k_max_mac_size)
    {
        ++m_stats.dropped;
        return 0;
    }

    header h;
    h.version = req.version;
    h.mode = mode::server;
    h.poll = clamp_poll(req.poll);
    h.precision = m_info.precision;
    h.origin = req.transmit;

    const verdict v = rate_check(from, rx);
    if (v == verdict::drop)
    {
        return 0;
    }
    if (v == verdict::kod)
    {
        // RFC 5905 §7.4: stratum 0, kiss code in refid; timestamps other than origin undefined.
        h.leap = leap_indicator::unknown;
        h.stratum = 0;
        h.reference_id = kiss::rate;
        if (!ok(encode_header(h, reply)) || k_header_size > request.size())
        {
            return 0;
        }
        ++m_stats.kod_sent;
        return k_header_size;
    }

    // ── authentication ──────────────────────────────────────────
    bool sign = false;
    if (pkt.mac.present)
    {
        const size_t d =
            (m_options.macs != nullptr) ? m_options.macs->digest_size(pkt.mac.key_id) : 0U;
        bool valid = false;
        if (d != 0U && d == pkt.mac.digest.size() && d + 4U <= k_max_mac_size)
        {
            std::array<uint8_t, k_max_mac_size> expect{};
            const std::span<uint8_t> out{expect.data(), d};
            valid = ok(m_options.macs->compute(pkt.mac.key_id, request.first(pkt.mac.offset),
                                               out)) &&
                    constant_time_equal(out, pkt.mac.digest);
        }
        if (!valid)
        {
            ++m_stats.crypto_nak;
        }
        else
        {
            ++m_stats.authenticated;
        }
        sign = valid; // an invalid MAC is answered with a crypto-NAK (RFC 5905 §9.2, A.5.3)
    }

    // ── header from the clock ───────────────────────────────────
    const clock_quality q = m_clock.quality();
    const realtime_time t2 = m_clock.to_realtime(rx);
    if (synchronised(q))
    {
        h.leap = q.leap;
        h.stratum = m_info.stratum;
        h.reference_id = m_info.reference_id;
        h.root_delay = short_format::from_ns_ceil(m_info.root_delay);
        h.root_dispersion = short_format::from_ns_ceil(
            core::saturating_add(m_info.root_dispersion, q.max_error));
        if (m_info.reference_time.time_since_epoch().count() != 0)
        {
            h.reference = from_realtime(m_info.reference_time);
        }
    }
    else
    {
        h.leap = leap_indicator::unknown;
        h.stratum = k_max_stratum;
        h.reference_id = 0;
        h.root_delay = short_format::from_ns_ceil(m_info.root_delay);
        h.root_dispersion = short_format::from_ns_ceil(k_max_dispersion);
    }
    h.receive = from_realtime(t2);
    h.transmit = from_realtime(m_clock.realtime_now());
    if (!ok(encode_header(h, reply)))
    {
        return 0;
    }

    size_t len = k_header_size;
    if (pkt.mac.present)
    {
        if (sign)
        {
            const size_t d = pkt.mac.digest.size();
            store_be32(reply.data() + len, pkt.mac.key_id);
            if (!ok(m_options.macs->compute(pkt.mac.key_id, reply.first(k_header_size),
                                            reply.subspan(len + 4U, d))))
            {
                return 0;
            }
            len += 4U + d;
        }
        else
        {
            store_be32(reply.data() + len, 0U);
            len += k_crypto_nak_size;
        }
    }
    if (len > request.size())
    {
        return 0; // never amplify
    }
    ++m_stats.answered;
    return len;
}

} // namespace chronos::ntp
