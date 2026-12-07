// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/peer.hpp"

#include <array>
#include <cstring>

namespace chronos::ntp
{
namespace
{

constexpr uint8_t k_reach_window = 8; // reach register width

bool synchronised_enough(sync_state s) noexcept
{
    return s == sync_state::acquiring || s == sync_state::synchronised ||
           s == sync_state::holdover || s == sync_state::degraded;
}

} // namespace

errc peer::configure(const server_config& config, const peer_environment& env) noexcept
{
    *this = peer{};
    m_config = config;
    m_env = env;
    m_nts = nts_client{config.nts};
    const bool nts_partial = (config.nts.aead == nullptr) != (config.nts.cookies == nullptr);
    const bool bad = config.min_poll < k_min_poll || config.max_poll > k_max_poll ||
                     config.min_poll > config.max_poll || env.clock == nullptr ||
                     env.rng == nullptr || nts_partial ||
                     (config.key_id != 0U && (env.macs == nullptr || m_nts.configured())) ||
                     config.address.fam == sync::endpoint::family::none;
    if (bad)
    {
        m_state = peer_state::misconfigured;
        m_status = sync::reference_status::invalid;
        return errc::invalid_argument;
    }
    m_hpoll = config.min_poll;
    m_poll_target = config.min_poll;
    return errc::ok;
}

void peer::start(monotonic_time now) noexcept
{
    if (m_state == peer_state::misconfigured)
    {
        return;
    }
    m_state = peer_state::active;
    m_status = sync::reference_status::unreachable;
    m_cookie = timestamp64{};
    m_reach = 0;
    m_unreach = 0;
    m_burst_left = 0;
    m_polls_unanswered = 0;
    m_rate_floor = 0;
    m_hpoll = m_poll_target;
    m_next_poll = now;
}

void peer::stop() noexcept
{
    if (m_state == peer_state::misconfigured)
    {
        return;
    }
    m_state = peer_state::idle;
    m_status = sync::reference_status::inactive;
    m_cookie = timestamp64{};
    m_nts.clear_pending();
    m_next_poll = monotonic_time::max();
}

void peer::suspend() noexcept
{
    m_cookie = timestamp64{};
    m_nts.clear_pending();
}

monotonic_time peer::next_poll() const noexcept
{
    return (m_state == peer_state::active) ? m_next_poll : monotonic_time::max();
}

era_pivot peer::current_pivot() const noexcept
{
    era_pivot pivot = m_env.fallback_pivot;
    if (synchronised_enough(m_env.clock->quality().state))
    {
        const era_pivot centred = era_pivot::centred_on(m_env.clock->realtime_now());
        if (centred.unix_seconds > pivot.unix_seconds)
        {
            pivot = centred;
        }
    }
    return pivot;
}

result<size_t> peer::prepare_request(std::span<uint8_t> buffer) noexcept
{
    if (m_state != peer_state::active)
    {
        return errc::invalid_state;
    }
    // A random, non-zero transmit timestamp is the request cookie.
    std::array<uint8_t, 8> rnd{};
    errc e = m_env.rng->fill(rnd);
    if (!ok(e))
    {
        return e;
    }
    uint64_t cookie = 0;
    for (const uint8_t b : rnd)
    {
        cookie = (cookie << 8U) | b;
    }
    if (cookie == 0U)
    {
        cookie = 1U;
    }

    header h;
    h.leap = leap_indicator::none;
    h.version = k_version;
    h.mode = mode::client;
    h.poll = m_hpoll;
    h.precision = 0x20; // data-minimization §3
    h.transmit = timestamp64{cookie};
    e = encode_header(h, buffer);
    if (!ok(e))
    {
        return e;
    }
    size_t length = k_header_size;

    if (m_nts.configured())
    {
        e = m_nts.append_request(buffer, length, *m_env.rng);
        if (!ok(e))
        {
            return e;
        }
    }
    else if (m_config.key_id != 0U)
    {
        const size_t dlen = m_env.macs->digest_size(m_config.key_id);
        if (dlen != 16U && dlen != 20U)
        {
            // RFC 5905 A.5.7.3: a missing key stops the association rather than sending.
            m_state = peer_state::misconfigured;
            m_status = sync::reference_status::invalid;
            return errc::not_found;
        }
        if (buffer.size() < length + 4U + dlen)
        {
            return errc::no_resources;
        }
        store_be32(buffer.data() + length, m_config.key_id);
        e = m_env.macs->compute(m_config.key_id, buffer.first(length),
                                buffer.subspan(length + 4U, dlen));
        if (!ok(e))
        {
            return e;
        }
        length += 4U + dlen;
    }

    m_cookie = h.transmit;
    m_t1 = m_env.clock->monotonic_now();
    m_t1_from_transport = false;
    return length;
}

void peer::schedule_next(monotonic_time now) noexcept
{
    const int8_t upper = (m_rate_floor > m_config.max_poll) ? m_rate_floor : m_config.max_poll;
    if (m_hpoll < m_config.min_poll)
    {
        m_hpoll = m_config.min_poll;
    }
    if (m_hpoll > upper)
    {
        m_hpoll = upper;
    }
    if (m_hpoll < m_rate_floor)
    {
        m_hpoll = m_rate_floor;
    }
    m_next_poll = (m_burst_left > 0U) ? now + k_burst_interval : now + log2_to_ns(m_hpoll);
}

void peer::commit_poll(monotonic_time now, errc send_status) noexcept
{
    if (m_state != peer_state::active)
    {
        return;
    }
    if (send_status == errc::unavailable)
    {
        // Not sent and no poll consumed; the client waits for the transport to come back.
        m_cookie = timestamp64{};
        m_nts.clear_pending();
        return;
    }
    ++m_stats.requests;
    if (!ok(send_status))
    {
        ++m_stats.send_failures;
        m_cookie = timestamp64{};
        m_nts.clear_pending();
    }
    if (m_burst_left == 0U)
    {
        m_reach = static_cast<uint8_t>(m_reach << 1U);
        if (m_reach == 0U)
        {
            if (m_config.initial_burst && m_unreach == 0U)
            {
                m_burst_left = static_cast<uint8_t>(k_burst_count - 1U);
                m_unreach = 1;
            }
            else if (m_unreach < k_unreach_limit)
            {
                ++m_unreach;
            }
            else
            {
                ++m_hpoll; // back off while unreachable (A.5.7.1)
            }
        }
        else
        {
            m_unreach = 0;
            m_hpoll = m_poll_target;
        }
    }
    else
    {
        --m_burst_left;
    }
    if (m_polls_unanswered < UINT8_MAX)
    {
        ++m_polls_unanswered;
    }
    if (m_reach == 0U && m_polls_unanswered >= k_reach_window &&
        m_status != sync::reference_status::rate_limited)
    {
        m_status = sync::reference_status::unreachable;
    }
    schedule_next(now);
}

void peer::on_tx_complete(errc status, const sync::transport_timestamp& tx_time) noexcept
{
    if (!ok(status))
    {
        ++m_stats.send_failures;
        m_cookie = timestamp64{};
        m_nts.clear_pending();
        return;
    }
    if (tx_time.kind == sync::timestamp_kind::software && !m_cookie.is_zero())
    {
        m_t1 = monotonic_time{tx_time.value};
        m_t1_from_transport = true;
    }
}

void peer::set_poll_target(int8_t exponent) noexcept
{
    if (exponent < m_config.min_poll)
    {
        exponent = m_config.min_poll;
    }
    if (exponent > m_config.max_poll)
    {
        exponent = m_config.max_poll;
    }
    m_poll_target = exponent;
}

response_status peer::verify_auth(const packet_view& packet, std::span<uint8_t> scratch) noexcept
{
    if (m_nts.configured())
    {
        if (packet.hdr.is_kiss_of_death())
        {
            return m_nts.kod_matches(packet) ? response_status::accepted
                                             : response_status::auth_failed;
        }
        return ok(m_nts.verify_response(packet, scratch)) ? response_status::accepted
                                                           : response_status::auth_failed;
    }
    if (m_config.key_id == 0U || packet.hdr.is_kiss_of_death())
    {
        return response_status::accepted;
    }
    const mac_trailer& mac = packet.mac;
    if (!mac.present || mac.is_crypto_nak() || mac.key_id != m_config.key_id)
    {
        return response_status::auth_failed;
    }
    const size_t dlen = m_env.macs->digest_size(mac.key_id);
    if (dlen != mac.digest.size() || dlen > 20U)
    {
        return response_status::auth_failed;
    }
    std::array<uint8_t, 20> expect{};
    if (!ok(m_env.macs->compute(mac.key_id, packet.bytes.first(mac.offset),
                                std::span<uint8_t>{expect}.first(dlen))))
    {
        return response_status::auth_failed;
    }
    return constant_time_equal(std::span<const uint8_t>{expect}.first(dlen), mac.digest)
               ? response_status::accepted
               : response_status::auth_failed;
}

void peer::handle_kod(const header& h) noexcept
{
    if (h.reference_id == kiss::deny || h.reference_id == kiss::rstr)
    {
        ++m_stats.kod_deny;
        m_state = peer_state::denied;
        m_status = sync::reference_status::denied;
        m_next_poll = monotonic_time::max();
        return;
    }
    if (h.reference_id == kiss::rate)
    {
        ++m_stats.kod_rate;
        int8_t floor = static_cast<int8_t>(m_hpoll + 1);
        if (h.poll > floor)
        {
            floor = h.poll;
        }
        if (floor > k_max_rate_poll)
        {
            floor = (m_hpoll > k_max_rate_poll) ? m_hpoll : k_max_rate_poll;
        }
        if (floor > m_rate_floor)
        {
            m_rate_floor = floor;
        }
        m_hpoll = (m_hpoll > m_rate_floor) ? m_hpoll : m_rate_floor;
        m_burst_left = 0;
        m_status = sync::reference_status::rate_limited;
        // Reschedule relative to the last request so the next one honours the new interval.
        m_next_poll = m_t1 + log2_to_ns(m_hpoll);
        return;
    }
    if (h.reference_id == kiss::ntsn && m_nts.configured())
    {
        m_nts.note_nak();
    }
    ++m_stats.kod_other;
}

peer_result peer::process(const packet_view& packet, const sync::endpoint& from,
                          monotonic_time t4, std::span<uint8_t> scratch) noexcept
{
    peer_result out;
    const header& h = packet.hdr;
    if (!(from == m_config.address))
    {
        out.status = response_status::wrong_source;
        return out;
    }
    ++m_stats.responses;
    if (h.mode != mode::server)
    {
        out.status = response_status::not_server_mode;
        return out;
    }
    if (h.version < 1U || h.version > k_version)
    {
        out.status = response_status::bad_version;
        return out;
    }
    if (m_state != peer_state::active || m_cookie.is_zero())
    {
        ++m_stats.unsolicited;
        out.status = response_status::unsolicited;
        return out;
    }
    // RFC 5905 §7.4: receive/transmit timestamps of a KoD are undefined, so the zero and
    // duplicate tests apply to ordinary responses only.
    const bool kod = h.is_kiss_of_death();
    if (!kod && h.transmit.is_zero())
    {
        out.status = response_status::zero_transmit;
        ++m_stats.bad_timestamps;
        return out;
    }
    if (!kod && h.transmit == m_last_transmit)
    {
        ++m_stats.duplicate;
        out.status = response_status::duplicate;
        return out;
    }
    if (!(h.origin == m_cookie))
    {
        ++m_stats.bogus_origin;
        out.status = response_status::bogus_origin;
        return out;
    }
    const response_status auth = verify_auth(packet, scratch);
    if (auth != response_status::accepted)
    {
        ++m_stats.auth_failed;
        out.status = auth;
        return out;
    }

    // The packet answers our request: use it at most once (RFC 5905 §8 replay protection).
    m_cookie = timestamp64{};
    m_nts.clear_pending();

    if (kod)
    {
        handle_kod(h);
        out.status = response_status::kiss_of_death;
        return out;
    }

    exchange x;
    x.t1 = m_t1;
    x.t4 = t4;
    x.local_precision = m_env.precision;
    x.pivot = current_pivot();
    response_status why = response_status::accepted;
    const result<sample> s = compute_sample(h, x, why);
    if (!s)
    {
        switch (why)
        {
        case response_status::unsynchronised:
            ++m_stats.unsynchronised;
            m_status = sync::reference_status::unsynchronised;
            break;
        case response_status::bad_header:
            ++m_stats.bad_header;
            m_status = sync::reference_status::invalid;
            break;
        default:
            ++m_stats.bad_timestamps;
            m_status = sync::reference_status::invalid;
            break;
        }
        out.status = why;
        return out;
    }

    m_last_transmit = h.transmit;
    ++m_stats.accepted;
    m_reach = static_cast<uint8_t>(m_reach | 1U);
    m_polls_unanswered = 0;
    m_status = sync::reference_status::reachable;
    out.status = response_status::accepted;
    out.measurement = s.value();
    out.trust = (m_nts.configured() || m_config.key_id != 0U) ? trust_level::authenticated
                                                              : trust_level::unauthenticated;
    return out;
}

} // namespace chronos::ntp
