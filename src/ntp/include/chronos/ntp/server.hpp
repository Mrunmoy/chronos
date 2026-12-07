// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy

/// @file server.hpp
/// @brief NTP server (mode 4 replies to mode 3 requests) driven by a core::clock_reader.
///
/// Behaviour and sources (RFC 5905 §7.3, §8, §9.2 "fast_xmit", A.5.3; RFC 8633 §5.4 and §6.3):
/// * Only mode 3 requests with version 1..4 are answered; everything else is dropped silently.
///   The reply echoes the version, copies the request transmit timestamp into origin, sets
///   receive = local realtime of the receive instant and transmit = realtime when the reply is
///   built. Extension fields are ignored (RFC 7822: unknown fields MUST be ignored); NTS is not
///   served.
/// * Header variables: leap indicator from clock_quality::leap; root dispersion =
///   server_info::root_dispersion + clock_quality::max_error. Stratum, reference id, root delay
///   and reference time come from server_info, because clock_quality has no stratum (see the
///   report: proposed contract addition).
/// * Unsynchronised (state not synchronised/degraded/holdover, max_error unbounded, or stratum
///   outside 1..15): LI = 3 and stratum 16 ("unsynchronized", RFC 5905 Figure 11) on the wire,
///   reference id 0. Conservative decision: RFC 5905 notes 16 is "customarily mapped" to 0 in
///   packets, but 0 is the KoD stratum; 16 cannot be mistaken for a KoD and clients reject it.
/// * MAC (RFC 5905 §7.3, §9.2): a request with a valid MAC is answered with a MAC under the same
///   key; an unknown key or a failed digest is answered with a crypto-NAK (4 zero octets); a
///   request carrying a crypto-NAK is dropped.
/// * Rate limiting (RFC 8633 §6.3, RFC 5905 §7.4): a bounded per-source table with a leaky
///   bucket (mean interval, burst). Over the limit, at most one KoD RATE per kod_interval is sent
///   to that source; other packets are dropped. When the table is full the least recently seen
///   entry is evicted. A KoD copies origin and carries zero receive/transmit timestamps.
/// * Amplification: a reply is never longer than its request.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/ntp/crypto.hpp"
#include "chronos/ntp/packet.hpp"
#include "chronos/sync/transport.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace chronos::ntp
{

/// @brief Stratum and provenance of the time this server distributes.
struct server_info
{
    uint8_t stratum{0};             ///< 1..15 when serving; otherwise unsynchronised.
    uint32_t reference_id{0};       ///< ASCII for stratum 1, upstream IPv4 otherwise.
    nanoseconds root_delay{0};      ///< To the primary reference.
    nanoseconds root_dispersion{0}; ///< Upstream part; clock_quality::max_error is added.
    realtime_time reference_time{}; ///< Last update; zero leaves the field zero.
    int8_t precision{-20};          ///< log2 s.
};

struct rate_limit_params
{
    nanoseconds mean_interval{seconds{2}}; ///< Sustained interval allowed per source.
    uint32_t burst{8};                     ///< Requests allowed back to back.
    nanoseconds kod_interval{seconds{16}}; ///< At most one KoD RATE per source per interval.
    bool enabled{true};
};

struct server_options
{
    rate_limit_params rate{};
    mac_provider* macs{nullptr}; ///< Without it, MAC requests get a crypto-NAK.
    parse_limits limits{};
};

struct server_stats
{
    uint32_t received{0};
    uint32_t answered{0};
    uint32_t dropped{0}; ///< Malformed, wrong mode/version, or crypto-NAK requests.
    uint32_t rate_limited{0};
    uint32_t kod_sent{0};
    uint32_t crypto_nak{0};
    uint32_t authenticated{0};
    uint32_t evictions{0};
};

/// @brief One slot of the rate-limit table.
struct rate_entry
{
    sync::endpoint source{};
    monotonic_time last{};
    monotonic_time last_kod{};
    nanoseconds score{0}; ///< Leaky bucket level.
    bool used{false};
    bool kod_sent{false};
};

/// @brief Transport-free request handling; @p table bounds the rate-limit state.
class server_engine
{
public:
    server_engine(const core::clock_reader& clock, std::span<rate_entry> table) noexcept
        : m_clock(clock), m_table(table)
    {
    }

    void set_info(const server_info& info) noexcept
    {
        m_info = info;
    }
    void set_options(const server_options& options) noexcept
    {
        m_options = options;
    }
    [[nodiscard]] const server_info& info() const noexcept
    {
        return m_info;
    }

    /// @brief Build the reply to @p request from @p from received at local monotonic @p rx.
    /// @return Reply length; 0 means drop (nothing to send).
    [[nodiscard]] size_t handle(const sync::endpoint& from, std::span<const uint8_t> request,
                                monotonic_time rx, std::span<uint8_t> reply) noexcept;

    [[nodiscard]] const server_stats& stats() const noexcept
    {
        return m_stats;
    }
    void clear_rate_table() noexcept;

    /// @brief Whether @p q together with the configured stratum counts as synchronised.
    [[nodiscard]] bool synchronised(const clock_quality& q) const noexcept;

    [[nodiscard]] const core::clock_reader& clock() const noexcept
    {
        return m_clock;
    }

private:
    enum class verdict : uint8_t
    {
        allow,
        kod,
        drop,
    };
    [[nodiscard]] verdict rate_check(const sync::endpoint& from, monotonic_time now) noexcept;

    const core::clock_reader& m_clock;
    std::span<rate_entry> m_table;
    server_info m_info{};
    server_options m_options{};
    server_stats m_stats{};
};

/// @brief Receive instant: the transport's software timestamp if present, else now.
[[nodiscard]] monotonic_time server_receive_time(const core::clock_reader& clock,
                                                 const sync::transport_timestamp& ts) noexcept;

/// @brief Server bound to a datagram transport; replies are sent from on_receive.
/// @tparam RateEntries Capacity of the per-source rate-limit table.
template <size_t RateEntries = 256>
class ntp_server final : public sync::transport_observer
{
public:
    static_assert(RateEntries >= 1U, "rate table needs at least one entry");

    explicit ntp_server(const core::clock_reader& clock) noexcept
        : m_engine(clock, m_table)
    {
    }
    ~ntp_server()
    {
        detach();
    }
    ntp_server(const ntp_server&) = delete;
    ntp_server& operator=(const ntp_server&) = delete;

    void set_info(const server_info& info) noexcept
    {
        m_engine.set_info(info);
    }
    void set_options(const server_options& options) noexcept
    {
        m_engine.set_options(options);
    }

    [[nodiscard]] errc attach(sync::datagram_transport& transport) noexcept
    {
        if (m_transport != nullptr)
        {
            return errc::busy;
        }
        const errc e = transport.attach(*this);
        if (ok(e))
        {
            m_transport = &transport;
        }
        return e;
    }
    void detach() noexcept
    {
        if (m_transport != nullptr)
        {
            m_transport->detach();
            m_transport = nullptr;
        }
    }

    [[nodiscard]] const server_engine& engine() const noexcept
    {
        return m_engine;
    }
    [[nodiscard]] uint32_t send_failures() const noexcept
    {
        return m_send_failures;
    }

    // Inline overrides: no key function, so RTTI-enabled code may use this class.
    void on_transport_state(sync::transport_state) noexcept override
    {
    }
    void on_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                    const sync::transport_timestamp& rx_time) noexcept override
    {
        if (m_transport == nullptr)
        {
            return;
        }
        const size_t n = m_engine.handle(
            source, payload, server_receive_time(m_engine.clock(), rx_time), m_buffer);
        if (n == 0U)
        {
            return;
        }
        sync::tx_request r; // send() copies the payload, so one buffer suffices
        r.destination = source;
        r.payload = std::span<const uint8_t>{m_buffer.data(), n};
        if (!ok(m_transport->send(r)))
        {
            ++m_send_failures;
        }
    }
    void on_tx_complete(uint32_t, errc, const sync::transport_timestamp&) noexcept override
    {
    }

private:
    std::array<rate_entry, RateEntries> m_table{};
    server_engine m_engine;
    std::array<uint8_t, k_header_size + k_max_mac_size> m_buffer{};
    sync::datagram_transport* m_transport{nullptr};
    uint32_t m_send_failures{0};
};

} // namespace chronos::ntp
