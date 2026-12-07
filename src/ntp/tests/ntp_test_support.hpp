// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file ntp_test_support.hpp
/// @brief Deterministic fakes for NTP tests: manual clock, scripted randomness, recording sink
///        and an in-memory transport, plus a minimal scripted NTP server.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/ntp/crypto.hpp"
#include "chronos/ntp/packet.hpp"
#include "chronos/sync/observation.hpp"
#include "chronos/sync/transport.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <deque>
#include <vector>

namespace chronos::ntp::test
{

/// @brief Manually advanced local clock. realtime = monotonic + offset.
class manual_clock final : public core::clock_reader
{
public:
    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        return mono;
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override
    {
        return realtime_time{mono.time_since_epoch() + realtime_offset};
    }
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        return realtime_time{t.time_since_epoch() + realtime_offset};
    }
    [[nodiscard]] clock_quality quality() const noexcept override
    {
        return q;
    }
    void advance(nanoseconds d) noexcept
    {
        mono += d;
    }

    monotonic_time mono{seconds{1000}};
    nanoseconds realtime_offset{0};
    clock_quality q{};
};

/// @brief xorshift64* stream (deterministic, test only), with injectable failure.
class test_random final : public random_source
{
public:
    explicit test_random(uint64_t seed = 0x9E3779B97F4A7C15ULL) noexcept
        : m_state(seed)
    {
    }
    [[nodiscard]] errc fill(std::span<uint8_t> out) noexcept override
    {
        if (fail)
        {
            return errc::unavailable;
        }
        for (uint8_t& b : out)
        {
            m_state ^= m_state >> 12U;
            m_state ^= m_state << 25U;
            m_state ^= m_state >> 27U;
            b = static_cast<uint8_t>((m_state * 0x2545F4914F6CDD1DULL) >> 56U);
        }
        return errc::ok;
    }
    bool fail{false};

private:
    uint64_t m_state;
};

class recording_sink final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& obs) noexcept override
    {
        observations.push_back(obs);
    }
    void on_reference_status(sync::reference_id source,
                             sync::reference_status status) noexcept override
    {
        statuses.emplace_back(source, status);
    }
    [[nodiscard]] sync::reference_status last_status(sync::reference_id id) const
    {
        for (auto it = statuses.rbegin(); it != statuses.rend(); ++it)
        {
            if (it->first == id)
            {
                return it->second;
            }
        }
        return sync::reference_status::inactive;
    }
    std::vector<sync::time_observation> observations;
    std::vector<std::pair<sync::reference_id, sync::reference_status>> statuses;
};

/// @brief In-memory transport: records sends; the test drives receive/completion callbacks.
class fake_transport final : public sync::datagram_transport
{
public:
    struct sent
    {
        sync::endpoint destination;
        std::vector<uint8_t> payload;
        uint32_t token;
    };

    [[nodiscard]] sync::transport_caps caps() const noexcept override
    {
        sync::transport_caps c;
        c.max_payload = 1500;
        c.software_rx_timestamps = true;
        c.software_tx_timestamps = true;
        return c;
    }
    [[nodiscard]] sync::transport_state state() const noexcept override
    {
        return current;
    }
    [[nodiscard]] errc attach(sync::transport_observer& o) noexcept override
    {
        if (observer != nullptr && observer != &o)
        {
            return errc::busy;
        }
        observer = &o;
        return errc::ok;
    }
    void detach() noexcept override
    {
        observer = nullptr;
    }
    [[nodiscard]] errc send(const sync::tx_request& r) noexcept override
    {
        if (observer == nullptr)
        {
            return errc::invalid_state;
        }
        if (current != sync::transport_state::available)
        {
            return errc::unavailable;
        }
        if (send_result != errc::ok)
        {
            return send_result;
        }
        sends.push_back(sent{r.destination, {r.payload.begin(), r.payload.end()}, r.token});
        return errc::ok;
    }
    [[nodiscard]] errc cancel(uint32_t token) noexcept override
    {
        cancelled.push_back(token);
        return errc::ok;
    }

    void set_state(sync::transport_state s)
    {
        current = s;
        if (observer != nullptr)
        {
            observer->on_transport_state(s);
        }
    }
    void deliver(const sync::endpoint& from, std::span<const uint8_t> bytes,
                 sync::transport_timestamp ts = {})
    {
        if (observer != nullptr)
        {
            observer->on_receive(from, bytes, ts);
        }
    }
    void complete(uint32_t token, errc status, sync::transport_timestamp ts = {})
    {
        if (observer != nullptr)
        {
            observer->on_tx_complete(token, status, ts);
        }
    }

    sync::transport_state current{sync::transport_state::available};
    sync::transport_observer* observer{nullptr};
    errc send_result{errc::ok};
    std::vector<sent> sends;
    std::vector<uint32_t> cancelled;
};

/// @brief Test MAC (NOT cryptographic): keyed FNV-1a spread over 16 or 20 octets.
class toy_mac final : public mac_provider
{
public:
    [[nodiscard]] size_t digest_size(uint32_t key_id) const noexcept override
    {
        return (key_id == 7U) ? 16U : (key_id == 9U ? 20U : 0U);
    }
    [[nodiscard]] errc compute(uint32_t key_id, std::span<const uint8_t> message,
                               std::span<uint8_t> out) noexcept override
    {
        if (out.size() != digest_size(key_id))
        {
            return errc::invalid_argument;
        }
        uint64_t h = 1469598103934665603ULL ^ key_id ^ secret;
        for (const uint8_t b : message)
        {
            h = (h ^ b) * 1099511628211ULL;
        }
        for (size_t i = 0; i < out.size(); ++i)
        {
            h = (h ^ i) * 1099511628211ULL;
            out[i] = static_cast<uint8_t>(h >> 32U);
        }
        return errc::ok;
    }
    uint64_t secret{0x5EC2E7};
};

/// @brief Build a server response for a captured request.
struct response_spec
{
    leap_indicator leap{leap_indicator::none};
    uint8_t version{4};
    uint8_t stratum{2};
    int8_t poll{6};
    int8_t precision{-20};
    nanoseconds root_delay{milliseconds{10}};
    nanoseconds root_dispersion{milliseconds{20}};
    uint32_t reference_id{0x0A000001};
    realtime_time t2{};
    realtime_time t3{};
    bool echo_origin{true};
};

inline std::vector<uint8_t> make_response(std::span<const uint8_t> request,
                                          const response_spec& s)
{
    const result<header> req = decode_header(request);
    header h;
    h.leap = s.leap;
    h.version = s.version;
    h.mode = mode::server;
    h.stratum = s.stratum;
    h.poll = s.poll;
    h.precision = s.precision;
    h.root_delay = short_format::from_ns_ceil(s.root_delay);
    h.root_dispersion = short_format::from_ns_ceil(s.root_dispersion);
    h.reference_id = s.reference_id;
    h.reference = from_realtime(s.t2 - seconds{10});
    h.origin = s.echo_origin ? req.value().transmit : timestamp64{0x1234};
    h.receive = from_realtime(s.t2);
    h.transmit = from_realtime(s.t3);
    std::vector<uint8_t> out(k_header_size);
    EXPECT_EQ(encode_header(h, out), errc::ok);
    return out;
}

inline void append_mac(std::vector<uint8_t>& pkt, mac_provider& macs, uint32_t key_id)
{
    const size_t len = pkt.size();
    const size_t d = macs.digest_size(key_id);
    pkt.resize(len + 4 + d);
    store_be32(pkt.data() + len, key_id);
    EXPECT_EQ(macs.compute(key_id, std::span<const uint8_t>{pkt.data(), len},
                           std::span<uint8_t>{pkt.data() + len + 4, d}),
              errc::ok);
}

} // namespace chronos::ntp::test
