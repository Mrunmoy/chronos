// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy

// libFuzzer harness for chronos::ntp: packet decoder, client response handling (SNTP and the
// full NTP client with filter/selection) and server request handling.
//
// Input layout: byte 0 selects flags, the rest is a sequence of datagrams, each prefixed by a
// 2-byte length and a 1-byte "time step" (ms). Flag bit 0 patches the origin field of client
// responses with the outstanding transmit cookie so validation reaches the deep paths.

#include "chronos/ntp/ntp_client.hpp"
#include "chronos/ntp/server.hpp"
#include "chronos/ntp/sntp_client.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

namespace
{

using namespace chronos;
using namespace chronos::ntp;

class fuzz_clock final : public core::clock_reader
{
public:
    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        return mono;
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override
    {
        return to_realtime(mono);
    }
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        return realtime_time{t.time_since_epoch() + seconds{1'767'225'600}};
    }
    [[nodiscard]] clock_quality quality() const noexcept override
    {
        clock_quality q;
        q.state = sync_state::synchronised;
        q.leap = leap_indicator::none;
        q.max_error = microseconds{100};
        return q;
    }
    monotonic_time mono{seconds{1000}};
};

class fuzz_random final : public random_source
{
public:
    [[nodiscard]] errc fill(std::span<uint8_t> out) noexcept override
    {
        for (uint8_t& b : out)
        {
            m_state = m_state * 6364136223846793005ULL + 1442695040888963407ULL;
            b = static_cast<uint8_t>(m_state >> 56U);
        }
        return errc::ok;
    }

private:
    uint64_t m_state{1};
};

class null_sink final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& o) noexcept override
    {
        // Observations must stay self-consistent whatever the input.
        if (o.uncertainty < nanoseconds{0} || o.delay < nanoseconds{0})
        {
            __builtin_fprintf(stderr, "obs delay=%lld unc=%lld\n", static_cast<long long>(o.delay.count()),
                             static_cast<long long>(o.uncertainty.count()));
            __builtin_trap();
        }
    }
    void on_reference_status(sync::reference_id, sync::reference_status) noexcept override
    {
    }
};

class loop_transport final : public sync::datagram_transport
{
public:
    [[nodiscard]] sync::transport_caps caps() const noexcept override
    {
        return sync::transport_caps{1500, true, false, false, false, false};
    }
    [[nodiscard]] sync::transport_state state() const noexcept override
    {
        return sync::transport_state::available;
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
        if (r.payload.size() >= k_header_size)
        {
            std::memcpy(last_transmit.data(), r.payload.data() + 40, 8);
            last_destination = r.destination;
        }
        return errc::ok;
    }
    [[nodiscard]] errc cancel(uint32_t) noexcept override
    {
        return errc::ok;
    }
    sync::transport_observer* observer{nullptr};
    std::array<uint8_t, 8> last_transmit{};
    sync::endpoint last_destination{};
};

const sync::endpoint k_a = sync::endpoint::ipv4(192, 0, 2, 1, k_port);
const sync::endpoint k_b = sync::endpoint::ipv4(192, 0, 2, 2, k_port);

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1U)
    {
        return 0;
    }
    const uint8_t flags = data[0];
    const std::span<const uint8_t> in{data + 1, size - 1U};

    // Decoder on the whole input, both limit settings.
    {
        const result<packet_view> v = parse_packet(in, parse_limits{});
        if (v)
        {
            if (v.value().extension_count > parse_limits{}.max_extension_fields)
            {
                __builtin_trap();
            }
        }
        const result<header> h = decode_header(in);
        if (h)
        {
            std::array<uint8_t, k_header_size> re{};
            if (!ok(encode_header(h.value(), re)) || std::memcmp(re.data(), in.data(), 48) != 0)
            {
                __builtin_trap(); // header encode/decode must round-trip
            }
        }
    }

    fuzz_clock clock;
    fuzz_random rng;
    null_sink sink;
    loop_transport t_sntp;
    loop_transport t_ntp;
    loop_transport t_srv;
    sntp_client sntp{clock, rng, sink};
    ntp_client<2> ntpc{clock, rng, sink};
    ntp_server<4> server{clock};
    server_info si;
    si.stratum = 2;
    server.set_info(si);

    server_config cfg;
    cfg.address = k_a;
    cfg.initial_burst = (flags & 2U) != 0U;
    if (!ok(sntp.configure(cfg)) || !ok(sntp.attach(t_sntp)))
    {
        return 0;
    }
    std::array<server_config, 2> cfgs{cfg, cfg};
    cfgs[1].address = k_b;
    if (!ok(ntpc.configure(cfgs)) || !ok(ntpc.attach(t_ntp)) || !ok(server.attach(t_srv)))
    {
        return 0;
    }

    std::array<uint8_t, 1500> pkt{};
    size_t pos = 0;
    while (pos + 3U <= in.size())
    {
        const size_t len = (static_cast<size_t>(in[pos]) << 8U | in[pos + 1U]) % pkt.size();
        const uint8_t step = in[pos + 2U];
        pos += 3U;
        const size_t n = (len < in.size() - pos) ? len : (in.size() - pos);
        std::memcpy(pkt.data(), in.data() + pos, n);
        pos += n;

        clock.mono += milliseconds{step} * ((flags & 4U) != 0U ? 1000 : 1);
        const monotonic_time due1 = sntp.service();
        const monotonic_time due2 = ntpc.service();
        if (due1 < clock.mono - seconds{1} || due2 < clock.mono - seconds{1})
        {
            __builtin_trap(); // a deadline in the past after service() means a busy loop
        }

        const std::span<const uint8_t> datagram{pkt.data(), n};
        if ((flags & 1U) != 0U && n >= k_header_size)
        {
            std::memcpy(pkt.data() + 24, t_sntp.last_transmit.data(), 8);
        }
        t_sntp.observer->on_receive(k_a, datagram, sync::transport_timestamp{});
        if ((flags & 1U) != 0U && n >= k_header_size)
        {
            std::memcpy(pkt.data() + 24, t_ntp.last_transmit.data(), 8);
        }
        t_ntp.observer->on_receive(t_ntp.last_destination, datagram, sync::transport_timestamp{});
        t_srv.observer->on_receive(k_b, datagram, sync::transport_timestamp{});
    }
    return 0;
}
