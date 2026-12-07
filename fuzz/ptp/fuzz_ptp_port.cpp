// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Port receive-path fuzzer. The input is a script of records driving one ordinary_clock:
//   byte 0           configuration selector (slave-only, delay mechanism, timestamp kinds)
//   then records     [op][len][len bytes]
//     op & 7 == 0    deliver payload as a received datagram (software rx timestamp = now)
//     op & 7 == 1    advance local time by len * 2^((op >> 3) & 31) ns, then service()
//     op & 7 == 2    complete the most recent send (status/timestamp from payload)
//     op & 7 == 3    transport link down/up
//     op & 7 == 4    discipline reports a synchronisation fault
//     op & 7 == 5    deliver payload with no rx timestamp
// Invariants checked: no crash/UB (sanitizers), observations have non-negative uncertainty
// and delay, next_deadline() never lies in the past after service(), bounded sends.

#include "chronos/ptp/port.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>

using namespace chronos;
using namespace chronos::ptp;

namespace
{

class clock_stub final : public core::clock_reader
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
        return realtime_time{t.time_since_epoch() + nanoseconds{1'700'000'000'000'000'000LL}};
    }
    [[nodiscard]] chronos::clock_quality quality() const noexcept override
    {
        chronos::clock_quality q;
        q.tai_offset_valid = true;
        q.tai_offset_s = 37;
        return q;
    }
    int64_t mono{1'000'000'000};
};

class sink_stub final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& o) noexcept override
    {
        if (o.uncertainty.count() < 0 || o.delay.count() < 0)
        {
            std::abort();
        }
        ++count;
    }
    void on_reference_status(sync::reference_id, sync::reference_status) noexcept override {}
    size_t count{0};
};

class transport_stub final : public sync::datagram_transport
{
public:
    [[nodiscard]] sync::transport_caps caps() const noexcept override
    {
        return {};
    }
    [[nodiscard]] sync::transport_state state() const noexcept override
    {
        return link;
    }
    [[nodiscard]] errc attach(sync::transport_observer& o) noexcept override
    {
        observer = &o;
        return errc::ok;
    }
    void detach() noexcept override
    {
        observer = nullptr;
    }
    [[nodiscard]] errc send(const sync::tx_request& r) noexcept override
    {
        if (r.payload.size() > 128U || ++sends > 100000U)
        {
            std::abort();
        }
        last_token = r.token;
        has_token = true;
        return errc::ok;
    }
    [[nodiscard]] errc cancel(uint32_t) noexcept override
    {
        return errc::not_found;
    }
    sync::transport_observer* observer{nullptr};
    sync::transport_state link{sync::transport_state::available};
    uint32_t last_token{0};
    bool has_token{false};
    size_t sends{0};
};

class identity_correlator final : public timestamp_correlator
{
public:
    [[nodiscard]] result<chronos::timestamp<monotonic_domain>>
    to_monotonic(uint8_t hw_clock, nanoseconds hw_time) const noexcept override
    {
        if (hw_clock != 0)
        {
            return errc::unavailable;
        }
        return chronos::timestamp<monotonic_domain>{monotonic_time{hw_time}, nanoseconds{10}};
    }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1)
    {
        return 0;
    }
    const uint8_t sel = data[0];
    port_config cfg;
    // Identity of the linuxptp slave in the seed captures, so captured Delay_Resp match.
    cfg.identity = clock_identity{{0x4e, 0x09, 0x5d, 0xff, 0xfe, 0xd1, 0x08, 0xaa}};
    cfg.slave_only = (sel & 1U) == 0U;
    cfg.delay = (sel & 2U) != 0U ? delay_mechanism::p2p : delay_mechanism::e2e;
    cfg.timestamp_fallback = (sel & 4U) != 0U;
    cfg.delay_filter_length = static_cast<uint8_t>((sel >> 4) & 0x0FU);
    cfg.log_announce_interval = 0;
    cfg.priority1 = (sel & 8U) != 0U ? 0 : 200;
    identity_correlator corr;
    const bool hardware = (sel & 0x40U) != 0U;
    cfg.correlator = &corr;
    cfg.use_udp_ipv4_multicast();

    clock_stub clock;
    sink_stub sink;
    transport_stub tp;
    ordinary_clock port(cfg, tp, clock, sink);
    if (port.start() != errc::ok)
    {
        std::abort();
    }

    size_t i = 1;
    for (int steps = 0; steps < 4096 && i + 2 <= size; ++steps)
    {
        const uint8_t op = data[i];
        const size_t len = data[i + 1];
        i += 2;
        const size_t avail = size - i < len ? size - i : len;
        const std::span<const uint8_t> payload{data + i, avail};
        i += avail;
        sync::transport_timestamp ts;
        ts.kind = hardware ? sync::timestamp_kind::hardware : sync::timestamp_kind::software;
        ts.value = nanoseconds{clock.mono};
        ts.uncertainty = nanoseconds{(op >> 3) & 0x1F};
        switch (op & 7U)
        {
        case 0:
            if (tp.observer != nullptr)
            {
                tp.observer->on_receive(sync::endpoint{}, payload, ts);
            }
            break;
        case 1:
        {
            const unsigned shift = (op >> 3) & 31U;
            clock.mono += static_cast<int64_t>(len) << shift;
            port.service();
            const monotonic_time d = port.next_deadline();
            if (d != monotonic_time::max() && d < monotonic_time{nanoseconds{clock.mono}})
            {
                std::abort();
            }
            break;
        }
        case 2:
            if (tp.has_token && tp.observer != nullptr)
            {
                const errc st = (avail > 0 && (payload[0] & 1U) != 0U) ? errc::timeout : errc::ok;
                if (avail > 1 && (payload[1] & 1U) != 0U)
                {
                    ts.kind = sync::timestamp_kind::none;
                }
                tp.observer->on_tx_complete(tp.last_token, st, ts);
            }
            break;
        case 3:
            if (tp.observer != nullptr)
            {
                tp.link = tp.link == sync::transport_state::available ? sync::transport_state::unavailable
                                                                       : sync::transport_state::available;
                tp.observer->on_transport_state(tp.link);
            }
            break;
        case 4: port.report_synchronization_fault(); break;
        default:
            if (tp.observer != nullptr)
            {
                tp.observer->on_receive(sync::endpoint{}, payload, sync::transport_timestamp{});
            }
            break;
        }
    }
    port.stop();
    return 0;
}
