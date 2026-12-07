// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy

/// @file posix_udp.hpp
/// @brief TEST-ONLY POSIX UDP datagram_transport and system clock reader for interop tests.
///        Single-threaded: the test drives pump(). Not part of the library.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/sync/transport.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <array>
#include <cstring>
#include <deque>

namespace chronos::ntp::interop
{

inline nanoseconds read_clock(clockid_t id)
{
    timespec ts{};
    clock_gettime(id, &ts);
    return seconds{ts.tv_sec} + nanoseconds{ts.tv_nsec};
}

/// @brief The host clocks; the quality is configured by the test (the host clock is assumed to
///        be good, which is all a loopback interop test needs).
class system_clock_reader final : public core::clock_reader
{
public:
    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        return monotonic_time{read_clock(CLOCK_MONOTONIC)};
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override
    {
        return realtime_time{read_clock(CLOCK_REALTIME)};
    }
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        const nanoseconds m = read_clock(CLOCK_MONOTONIC);
        const nanoseconds r = read_clock(CLOCK_REALTIME);
        return realtime_time{r + (t.time_since_epoch() - m)};
    }
    [[nodiscard]] clock_quality quality() const noexcept override
    {
        return q;
    }
    clock_quality q{};
};

class posix_udp_transport final : public sync::datagram_transport
{
public:
    posix_udp_transport() = default;
    posix_udp_transport(const posix_udp_transport&) = delete;
    posix_udp_transport& operator=(const posix_udp_transport&) = delete;
    ~posix_udp_transport()
    {
        if (m_fd >= 0)
        {
            ::close(m_fd);
        }
    }

    /// @brief Bind to @p addr:@p port (port 0: ephemeral). @return false on failure.
    bool open(const char* addr, uint16_t port)
    {
        m_fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
        if (m_fd < 0)
        {
            return false;
        }
        const int one = 1;
        ::setsockopt(m_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(port);
        ::inet_pton(AF_INET, addr, &sa.sin_addr);
        return ::bind(m_fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) == 0;
    }

    [[nodiscard]] sync::transport_caps caps() const noexcept override
    {
        sync::transport_caps c;
        c.max_payload = 1472;
        c.software_rx_timestamps = true;
        return c;
    }
    [[nodiscard]] sync::transport_state state() const noexcept override
    {
        return (m_fd >= 0) ? sync::transport_state::available
                           : sync::transport_state::unavailable;
    }
    [[nodiscard]] errc attach(sync::transport_observer& o) noexcept override
    {
        if (m_observer != nullptr && m_observer != &o)
        {
            return errc::busy;
        }
        m_observer = &o;
        return errc::ok;
    }
    void detach() noexcept override
    {
        m_observer = nullptr;
        m_done.clear();
    }
    [[nodiscard]] errc send(const sync::tx_request& r) noexcept override
    {
        if (m_observer == nullptr)
        {
            return errc::invalid_state;
        }
        if (m_fd < 0)
        {
            return errc::unavailable;
        }
        if (r.destination.fam != sync::endpoint::family::ipv4)
        {
            return errc::invalid_argument;
        }
        if (m_done.size() >= 64U)
        {
            return errc::would_block;
        }
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(r.destination.port);
        std::memcpy(&sa.sin_addr, r.destination.address.data(), 4);
        const ssize_t n = ::sendto(m_fd, r.payload.data(), r.payload.size(), 0,
                                   reinterpret_cast<sockaddr*>(&sa), sizeof sa);
        const errc st = (n == static_cast<ssize_t>(r.payload.size())) ? errc::ok : errc::rejected;
        m_done.push_back({r.token, st});
        return errc::ok;
    }
    [[nodiscard]] errc cancel(uint32_t token) noexcept override
    {
        for (auto& d : m_done)
        {
            if (d.token == token)
            {
                d.status = errc::cancelled;
                return errc::ok;
            }
        }
        return errc::not_found;
    }

    /// @brief Deliver completions, then wait up to @p timeout for datagrams and deliver them.
    void pump(nanoseconds timeout)
    {
        while (!m_done.empty() && m_observer != nullptr)
        {
            const completion c = m_done.front();
            m_done.pop_front();
            m_observer->on_tx_complete(c.token, c.status, sync::transport_timestamp{});
        }
        pollfd p{m_fd, POLLIN, 0};
        const auto ms = static_cast<int>(timeout.count() / 1'000'000);
        if (::poll(&p, 1, ms < 0 ? 0 : ms) <= 0)
        {
            return;
        }
        std::array<uint8_t, 2048> buf{};
        for (;;)
        {
            sockaddr_in from{};
            socklen_t fl = sizeof from;
            const ssize_t n = ::recvfrom(m_fd, buf.data(), buf.size(), 0,
                                         reinterpret_cast<sockaddr*>(&from), &fl);
            if (n < 0)
            {
                return;
            }
            sync::transport_timestamp ts;
            ts.kind = sync::timestamp_kind::software;
            ts.value = read_clock(CLOCK_MONOTONIC);
            sync::endpoint e;
            e.fam = sync::endpoint::family::ipv4;
            std::memcpy(e.address.data(), &from.sin_addr, 4);
            e.port = ntohs(from.sin_port);
            if (m_observer != nullptr)
            {
                m_observer->on_receive(e, std::span<const uint8_t>{buf.data(),
                                                                    static_cast<size_t>(n)},
                                       ts);
            }
        }
    }

private:
    struct completion
    {
        uint32_t token;
        errc status;
    };
    int m_fd{-1};
    sync::transport_observer* m_observer{nullptr};
    std::deque<completion> m_done;
};

} // namespace chronos::ntp::interop
