// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Drives the production PPS engine, pulse matcher and pps_time_reference with an arbitrary
// sequence of edges, time messages and service calls decoded from the input, and checks
// invariants: pulse numbering never goes backwards within a generation, observations refer to
// accepted pulses only, and labels are whole periods apart from each other.

#include "chronos/gnss/pps_reference.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace
{

using namespace chronos;

void check(bool ok)
{
    if (!ok)
    {
        std::abort();
    }
}

class checking_sink final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& o) noexcept override
    {
        check(o.kind == sync::reference_kind::pps || o.kind == sync::reference_kind::gnss);
        check(o.uncertainty.count() >= 0);
        if (o.kind == sync::reference_kind::pps)
        {
            check(o.reference.time_since_epoch().count() % 1'000'000'000 == 0);
        }
        ++count;
    }
    void on_reference_status(sync::reference_id, sync::reference_status) noexcept override
    {
    }
    uint32_t count{0};
};

struct reader
{
    const uint8_t* data;
    size_t size;
    size_t pos{0};

    template <typename T>
    T take()
    {
        T v{};
        const size_t n = (size - pos < sizeof(T)) ? size - pos : sizeof(T);
        std::memcpy(&v, data + pos, n);
        pos += n;
        return v;
    }
    bool more() const
    {
        return pos < size;
    }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    reader in{data, size};
    std::array<gnss::pps_window_entry, 8> window{};
    checking_sink sink;
    gnss::pps_reference_config rc;
    rc.emit_message_only = (size & 1U) != 0U;
    gnss::matcher_config mc;
    mc.max_flywheel = 2;
    gnss::pps_time_reference ref(rc, gnss::pps_config{}, mc, window, sink);

    int64_t now = 0;
    uint32_t generation = 0;
    uint64_t last_index = 0;
    for (int steps = 0; steps < 512 && in.more(); ++steps)
    {
        const auto op = in.take<uint8_t>();
        // Time advances by a fuzzed step, mostly near whole seconds.
        const auto step = in.take<int32_t>();
        now += (op & 0x80U) != 0U ? 1'000'000'000 + (step % 2'000'000) : step;
        const monotonic_time t{nanoseconds{now}};
        switch (op % 4U)
        {
        case 0:
        {
            gnss::pps_capture c{t, static_cast<gnss::signal_edge>((op >> 2U) % 3U),
                                (op & 0x20U) != 0U, in.take<uint32_t>()};
            const gnss::pulse_verdict v = ref.on_edge(c);
            if (v == gnss::pulse_verdict::accepted || v == gnss::pulse_verdict::anchored)
            {
                const gnss::pps_pulse& p = ref.engine().last_pulse();
                if (p.generation == generation)
                {
                    check(v == gnss::pulse_verdict::accepted && p.index > last_index);
                }
                generation = p.generation;
                last_index = p.index;
            }
            break;
        }
        case 1:
        case 2:
        {
            gnss::time_message m;
            m.received = t;
            m.utc = realtime_time{seconds{1'700'000'000 + in.take<int16_t>()}};
            m.validity = static_cast<gnss::fix_validity>(in.take<uint8_t>() % 3U);
            m.leap_second_label = (op & 0x40U) != 0U;
            m.leap = static_cast<leap_indicator>((op >> 4U) % 4U);
            ref.on_message(m);
            break;
        }
        default:
            ref.service(t);
            break;
        }
    }
    check(ref.observations() == sink.count);
    return 0;
}
