// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file ptp_test_support.hpp
/// @brief Deterministic test doubles for the PTP port: a settable clock reader, a recording
///        observation sink, a manual transport and a virtual-time multi-node network.

#pragma once

#include "chronos/ptp/port.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

namespace chronos::ptp::test
{

class fake_clock final : public core::clock_reader
{
public:
    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        return monotonic_time{nanoseconds{mono}};
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override
    {
        return to_realtime(monotonic_now());
    }
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        return realtime_time{t.time_since_epoch() + nanoseconds{realtime_offset}};
    }
    [[nodiscard]] chronos::clock_quality quality() const noexcept override
    {
        return q;
    }

    int64_t mono{1'000'000'000};
    int64_t realtime_offset{1'700'000'000'000'000'000LL};
    chronos::clock_quality q{};
};

class recording_sink final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& o) noexcept override
    {
        observations.push_back(o);
    }
    void on_reference_status(sync::reference_id, sync::reference_status s) noexcept override
    {
        statuses.push_back(s);
    }
    std::vector<sync::time_observation> observations;
    std::vector<sync::reference_status> statuses;
};

/// @brief Transport whose sends are recorded and whose completions/receptions are driven by
///        the test.
class manual_transport final : public sync::datagram_transport
{
public:
    struct sent
    {
        sync::endpoint to;
        std::vector<uint8_t> bytes;
        uint32_t token;
        bool want_ts;
    };

    [[nodiscard]] sync::transport_caps caps() const noexcept override
    {
        return sync::transport_caps{1500, true, true, false, false, true};
    }
    [[nodiscard]] sync::transport_state state() const noexcept override
    {
        return link;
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
        if (refuse != errc::ok)
        {
            return refuse;
        }
        log.push_back(sent{r.destination, {r.payload.begin(), r.payload.end()}, r.token, r.want_tx_timestamp});
        return errc::ok;
    }
    [[nodiscard]] errc cancel(uint32_t) noexcept override
    {
        return errc::not_found;
    }

    sync::transport_observer* observer{nullptr};
    sync::transport_state link{sync::transport_state::available};
    errc refuse{errc::ok};
    std::vector<sent> log;
};

/// @brief Virtual-time network of PTP nodes. Every node has its own monotonic clock
///        (true time scaled by 1 + rate_ppb and offset) and realtime offset. Packets are
///        delivered after a per-direction delay with software timestamps taken on the
///        receiving node's clock.
class network
{
public:
    struct node;

    class transport final : public sync::datagram_transport
    {
    public:
        transport(network& net, size_t index)
            : m_net(net)
            , m_index(index)
        {
        }
        [[nodiscard]] sync::transport_caps caps() const noexcept override
        {
            return sync::transport_caps{1500, true, true, true, true, true};
        }
        [[nodiscard]] sync::transport_state state() const noexcept override
        {
            return sync::transport_state::available;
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
            return m_net.send(m_index, r);
        }
        [[nodiscard]] errc cancel(uint32_t) noexcept override
        {
            return errc::not_found;
        }
        sync::transport_observer* observer{nullptr};

    private:
        network& m_net;
        size_t m_index;
    };

    struct node
    {
        fake_clock clock;
        std::unique_ptr<transport> tp;
        recording_sink sink;
        std::unique_ptr<ordinary_clock> port;
        int64_t offset{0};          ///< local = true * (1 + rate) + offset
        int64_t rate_ppb{0};
        bool connected{true};
        bool hardware{false};       ///< Emit hardware timestamps (hw = local + hw_offset).
        int64_t hw_offset{0};
        int64_t ts_uncertainty{0};
        std::function<int64_t()> rx_noise{};
    };

    [[nodiscard]] int64_t local_of(const node& n, int64_t true_ns) const
    {
        return true_ns + (true_ns / 1000) * n.rate_ppb / 1'000'000 + n.offset;
    }

    node& add(port_config cfg, int64_t offset, int64_t realtime_offset)
    {
        auto n = std::make_unique<node>();
        n->offset = offset;
        n->clock.realtime_offset = realtime_offset;
        n->clock.mono = local_of(*n, now);
        n->tp = std::make_unique<transport>(*this, nodes.size());
        cfg.use_udp_ipv4_multicast();
        n->port = std::make_unique<ordinary_clock>(cfg, *n->tp, n->clock, n->sink);
        nodes.push_back(std::move(n));
        return *nodes.back();
    }

    errc send(size_t from, const sync::tx_request& r)
    {
        node& src = *nodes[from];
        const int64_t local = src.clock.mono;
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            if (i == from || !src.connected || !nodes[i]->connected)
            {
                continue;
            }
            packet p;
            p.at = now + delay_ns + (from < i ? asym_ns : 0);
            p.to = i;
            p.from = from;
            p.bytes.assign(r.payload.begin(), r.payload.end());
            p.seq = m_seq++;
            m_packets.push_back(std::move(p));
        }
        completion c{from, r.token, local, r.want_tx_timestamp, m_seq++};
        if (synchronous_completion)
        {
            deliver(c);
        }
        else
        {
            m_completions.push_back(c);
        }
        return errc::ok;
    }

    void start_all()
    {
        for (auto& n : nodes)
        {
            ASSERT_EQ(n->port->start(), errc::ok);
        }
    }

    /// @brief Advance virtual true time to @p until, processing everything in order.
    void run_until(int64_t until)
    {
        for (int guard = 0; guard < 2'000'000; ++guard)
        {
            while (!m_completions.empty())
            {
                const completion c = m_completions.front();
                m_completions.pop_front();
                deliver(c);
            }
            int64_t next = until;
            for (const auto& p : m_packets)
            {
                next = std::min(next, p.at);
            }
            for (const auto& n : nodes)
            {
                const monotonic_time d = n->port->next_deadline();
                if (d != monotonic_time::max())
                {
                    // Invert local_of approximately, then nudge forward until reached.
                    int64_t t = d.time_since_epoch().count() - n->offset;
                    t -= (t / 1000) * n->rate_ppb / 1'000'000;
                    while (local_of(*n, t) < d.time_since_epoch().count())
                    {
                        ++t;
                    }
                    next = std::min(next, std::max(t, now));
                }
            }
            if (next > until)
            {
                next = until;
            }
            set_time(next);
            bool did = false;
            // Deliver due packets in send order.
            std::stable_sort(m_packets.begin(), m_packets.end(),
                             [](const packet& a, const packet& b) { return a.at != b.at ? a.at < b.at : a.seq < b.seq; });
            while (!m_packets.empty() && m_packets.front().at <= now)
            {
                packet p = std::move(m_packets.front());
                m_packets.erase(m_packets.begin());
                node& dst = *nodes[p.to];
                if (dst.tp->observer != nullptr && dst.connected)
                {
                    sync::transport_timestamp ts = stamp(dst, dst.clock.mono);
                    if (dst.rx_noise)
                    {
                        ts.value += nanoseconds{dst.rx_noise()};
                    }
                    const auto& ip = k_primary_ipv4;
                    dst.tp->observer->on_receive(sync::endpoint::ipv4(ip[0], ip[1], ip[2], ip[3], 319),
                                                 p.bytes, ts);
                }
                did = true;
            }
            for (auto& n : nodes)
            {
                if (n->port->next_deadline() <= n->clock.monotonic_now())
                {
                    n->port->service();
                    did = true;
                }
            }
            if (!did && now >= until && m_completions.empty())
            {
                return;
            }
        }
        FAIL() << "network did not settle";
    }

    sync::transport_timestamp stamp(const node& n, int64_t local) const
    {
        sync::transport_timestamp ts;
        ts.kind = n.hardware ? sync::timestamp_kind::hardware : sync::timestamp_kind::software;
        ts.value = nanoseconds{n.hardware ? local + n.hw_offset : local};
        ts.uncertainty = nanoseconds{n.ts_uncertainty};
        return ts;
    }

    void set_time(int64_t t)
    {
        now = t;
        for (auto& n : nodes)
        {
            n->clock.mono = local_of(*n, now);
        }
    }

    int64_t now{0};
    int64_t delay_ns{10'000};
    int64_t asym_ns{0}; ///< Extra delay from lower to higher node index.
    bool synchronous_completion{false};
    std::vector<std::unique_ptr<node>> nodes;

private:
    struct packet
    {
        int64_t at{0};
        size_t to{0};
        size_t from{0};
        std::vector<uint8_t> bytes;
        uint64_t seq{0};
    };
    struct completion
    {
        size_t from;
        uint32_t token;
        int64_t local;
        bool want_ts;
        uint64_t seq;
    };

    void deliver(const completion& c)
    {
        node& n = *nodes[c.from];
        if (n.tp->observer == nullptr)
        {
            return;
        }
        const sync::transport_timestamp ts = c.want_ts ? stamp(n, c.local) : sync::transport_timestamp{};
        n.tp->observer->on_tx_complete(c.token, errc::ok, ts);
    }

    std::vector<packet> m_packets;
    std::deque<completion> m_completions;
    uint64_t m_seq{0};
};

} // namespace chronos::ptp::test
