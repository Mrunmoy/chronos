// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/client_core.hpp"

namespace chronos::ntp
{
namespace
{

constexpr uint32_t k_index_shift = 24U;
constexpr uint32_t k_sequence_mask = (1U << k_index_shift) - 1U;

} // namespace

client_core::client_core(const core::clock_reader& clock, random_source& rng,
                         sync::observation_sink& sink, std::span<uint8_t> tx_buffer,
                         std::span<uint8_t> scratch) noexcept
    : m_clock(clock)
    , m_rng(rng)
    , m_sink(sink)
    , m_tx(tx_buffer)
    , m_scratch(scratch)
{
    m_reported.fill(sync::reference_status::inactive);
}

client_core::~client_core()
{
    // Derived clients detach in their destructors; this only guarantees that the transport
    // never calls into a destroyed observer (no virtual calls are possible here).
    if (m_transport != nullptr)
    {
        m_transport->detach();
        m_transport = nullptr;
    }
}

peer_environment client_core::environment(const client_options& options) noexcept
{
    peer_environment env;
    env.clock = &m_clock;
    env.rng = &m_rng;
    env.macs = options.macs;
    env.precision = options.precision;
    env.fallback_pivot = options.fallback_pivot;
    return env;
}

errc client_core::attach(sync::datagram_transport& transport) noexcept
{
    if (m_transport != nullptr)
    {
        return errc::busy;
    }
    if (peer_count() == 0U)
    {
        return errc::invalid_state;
    }
    const errc e = transport.attach(*this);
    if (!ok(e))
    {
        return e;
    }
    m_transport = &transport;
    m_available = transport.state() == sync::transport_state::available;
    const monotonic_time now = m_clock.monotonic_now();
    for (size_t i = 0; i < peer_count(); ++i)
    {
        peer_at(i).start(now);
    }
    report_all();
    return errc::ok;
}

void client_core::detach() noexcept
{
    if (m_transport == nullptr)
    {
        return;
    }
    for (size_t i = 0; i < peer_count(); ++i)
    {
        peer_at(i).stop();
        if (m_tokens[i] != 0U)
        {
            // Best effort: completion of an already finished request returns not_found.
            if (m_transport->cancel(m_tokens[i]) == errc::ok)
            {
                ++m_stats.cancelled;
            }
            m_tokens[i] = 0;
        }
    }
    m_transport->detach();
    m_transport = nullptr;
    m_available = false;
    on_stopped();
    report_all();
}

void client_core::report_status(size_t index) noexcept
{
    if (index >= k_max_peers_tracked)
    {
        return;
    }
    peer& p = peer_at(index);
    sync::reference_status s = p.status();
    if (m_transport != nullptr && !m_available && p.state() == peer_state::active)
    {
        s = sync::reference_status::unreachable;
    }
    if (s != m_reported[index])
    {
        m_reported[index] = s;
        m_sink.on_reference_status(p.config().id, s);
    }
}

void client_core::report_all() noexcept
{
    for (size_t i = 0; i < peer_count(); ++i)
    {
        report_status(i);
    }
}

monotonic_time client_core::earliest_poll() noexcept
{
    monotonic_time next = monotonic_time::max();
    for (size_t i = 0; i < peer_count(); ++i)
    {
        const monotonic_time t = peer_at(i).next_poll();
        if (t < next)
        {
            next = t;
        }
    }
    return next;
}

monotonic_time client_core::service() noexcept
{
    if (m_transport == nullptr || !m_available)
    {
        return monotonic_time::max();
    }
    const monotonic_time now = m_clock.monotonic_now();
    for (size_t i = 0; i < peer_count(); ++i)
    {
        peer& p = peer_at(i);
        if (p.next_poll() > now)
        {
            continue;
        }
        const result<size_t> len = p.prepare_request(m_tx);
        if (!len)
        {
            // Cannot form a request (entropy/MAC/NTS failure): skip this poll, never send a
            // predictable or unauthenticated substitute.
            p.commit_poll(now, errc::cancelled);
            report_status(i);
            continue;
        }
        m_sequence = (m_sequence + 1U) & k_sequence_mask;
        if (m_sequence == 0U)
        {
            m_sequence = 1U; // token 0 means "none outstanding"
        }
        sync::tx_request req;
        req.destination = p.config().address;
        req.payload = std::span<const uint8_t>{m_tx.data(), len.value()};
        req.token = (static_cast<uint32_t>(i) << k_index_shift) | m_sequence;
        m_tokens[i] = req.token;
        req.want_tx_timestamp = true;
        const errc e = m_transport->send(req);
        switch (e)
        {
        case errc::ok: break;
        case errc::unavailable: ++m_stats.send_unavailable; break;
        case errc::would_block: ++m_stats.send_would_block; break;
        default: ++m_stats.send_rejected; break;
        }
        p.commit_poll(now, e);
        if (e == errc::unavailable)
        {
            // The adapter knows better than its last state callback: stop until it recovers.
            m_available = false;
            for (size_t j = 0; j < peer_count(); ++j)
            {
                peer_at(j).suspend();
            }
            report_all();
            return monotonic_time::max();
        }
        if (e == errc::ok)
        {
            on_polled(i, now);
        }
        report_status(i);
    }
    return earliest_poll();
}

void client_core::handle_transport_state(sync::transport_state state) noexcept
{
    const bool was = m_available;
    m_available = state == sync::transport_state::available;
    if (!m_available)
    {
        for (size_t i = 0; i < peer_count(); ++i)
        {
            peer_at(i).suspend();
        }
    }
    report_all();
    if (m_available && !was && m_options.notifier != nullptr)
    {
        m_options.notifier->notify_service_due();
    }
}

void client_core::handle_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                             const sync::transport_timestamp& rx_time) noexcept
{
    ++m_stats.received;
    const monotonic_time t4 = (rx_time.kind == sync::timestamp_kind::software)
                                  ? monotonic_time{rx_time.value}
                                  : m_clock.monotonic_now();
    const result<packet_view> view = parse_packet(payload, m_options.limits);
    if (!view)
    {
        ++m_stats.malformed;
        return;
    }
    for (size_t i = 0; i < peer_count(); ++i)
    {
        peer& p = peer_at(i);
        if (!(p.config().address == source))
        {
            continue;
        }
        const monotonic_time before = p.next_poll();
        const peer_result r = p.process(view.value(), source, t4, m_scratch);
        if (r.status == response_status::accepted)
        {
            on_sample(i, r);
        }
        report_status(i);
        if (p.next_poll() < before && m_options.notifier != nullptr)
        {
            m_options.notifier->notify_service_due();
        }
        return;
    }
    ++m_stats.unmatched;
}

void client_core::handle_tx_complete(uint32_t token, errc status,
                                 const sync::transport_timestamp& tx_time) noexcept
{
    const size_t index = token >> k_index_shift;
    if (index >= peer_count() || token != m_tokens[index])
    {
        // Completion of an older request: its outcome no longer matters.
        return;
    }
    peer_at(index).on_tx_complete(status, tx_time);
    report_status(index);
}

} // namespace chronos::ntp
