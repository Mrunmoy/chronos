// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file posix_udp_transport.hpp
/// @brief Test-only Linux UDP/IPv4 multicast transport for PTP interop tests (not library code).
///
/// Event (319) and general (320) sockets bound to one interface, joined to 224.0.1.129.
/// Software timestamps come from SO_TIMESTAMPING (kernel software rx/tx timestamps, which are
/// CLOCK_REALTIME); the paired clock reader therefore uses CLOCK_REALTIME as its "monotonic"
/// timeline. Transmit timestamps are read from the socket error queue synchronously inside
/// send(), so on_tx_complete() runs before send() returns.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/sync/transport.hpp"

#include <arpa/inet.h>
#include <linux/errqueue.h>
#include <linux/net_tstamp.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstring>
#include <string>
#include <time.h>

namespace chronos::ptp::interop
{

class realtime_reader final : public core::clock_reader
{
public:
    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        return monotonic_time{nanoseconds{ts.tv_sec * 1'000'000'000LL + ts.tv_nsec}};
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override
    {
        return realtime_time{monotonic_now().time_since_epoch()};
    }
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        return realtime_time{t.time_since_epoch()};
    }
    [[nodiscard]] chronos::clock_quality quality() const noexcept override
    {
        return {};
    }
};

class posix_udp_transport final : public sync::datagram_transport
{
public:
    static constexpr int64_t k_ts_uncertainty_ns = 50'000; // software stamps on a veth

    ~posix_udp_transport()
    {
        close_all();
    }

    /// @return Empty string on success, else a description of the failing call.
    std::string open(const char* ifname, const char* ifaddr)
    {
        if (::inet_pton(AF_INET, ifaddr, &m_if_addr) != 1)
        {
            return "inet_pton";
        }
        for (size_t i = 0; i < 2; ++i)
        {
            const uint16_t port = i == 0 ? 319 : 320;
            int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
            if (fd < 0)
            {
                return "socket";
            }
            m_fd[i] = fd;
            const int one = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            if (::setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, ifname,
                             static_cast<socklen_t>(std::strlen(ifname))) != 0)
            {
                return "SO_BINDTODEVICE";
            }
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(port);
            a.sin_addr.s_addr = htonl(INADDR_ANY);
            if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0)
            {
                return "bind " + std::to_string(port);
            }
            ip_mreq m{};
            ::inet_pton(AF_INET, "224.0.1.129", &m.imr_multiaddr);
            m.imr_interface = m_if_addr;
            if (::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) != 0)
            {
                return "IP_ADD_MEMBERSHIP";
            }
            ::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &m_if_addr, sizeof m_if_addr);
            const int zero = 0;
            ::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &zero, sizeof zero);
            const int flags = SOF_TIMESTAMPING_RX_SOFTWARE | SOF_TIMESTAMPING_TX_SOFTWARE |
                              SOF_TIMESTAMPING_SOFTWARE | SOF_TIMESTAMPING_OPT_TSONLY;
            if (::setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPING, &flags, sizeof flags) != 0)
            {
                return "SO_TIMESTAMPING";
            }
        }
        return {};
    }

    /// @brief Receive and dispatch whatever is pending, waiting up to @p timeout_ms.
    void poll_once(int timeout_ms)
    {
        std::array<pollfd, 2> p{{{m_fd[0], POLLIN, 0}, {m_fd[1], POLLIN, 0}}};
        if (::poll(p.data(), p.size(), timeout_ms) <= 0)
        {
            return;
        }
        for (size_t i = 0; i < 2; ++i)
        {
            if ((p[i].revents & POLLIN) != 0)
            {
                receive(m_fd[i]);
            }
        }
    }

    [[nodiscard]] sync::transport_caps caps() const noexcept override
    {
        return sync::transport_caps{1472, true, true, false, false, true};
    }
    [[nodiscard]] sync::transport_state state() const noexcept override
    {
        return sync::transport_state::available;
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
    }
    [[nodiscard]] errc send(const sync::tx_request& r) noexcept override
    {
        if (r.destination.fam != sync::endpoint::family::ipv4 || m_observer == nullptr)
        {
            return errc::invalid_argument;
        }
        const int fd = r.destination.port == 319 ? m_fd[0] : m_fd[1];
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(r.destination.port);
        std::memcpy(&a.sin_addr, r.destination.address.data(), 4);
        if (::sendto(fd, r.payload.data(), r.payload.size(), 0, reinterpret_cast<sockaddr*>(&a),
                     sizeof a) < 0)
        {
            return errc::unavailable;
        }
        sync::transport_timestamp ts;
        if (r.want_tx_timestamp)
        {
            ts = tx_timestamp(fd);
        }
        m_observer->on_tx_complete(r.token, errc::ok, ts);
        return errc::ok;
    }
    [[nodiscard]] errc cancel(uint32_t) noexcept override
    {
        return errc::not_found;
    }

private:
    static sync::transport_timestamp stamp_from(msghdr& h)
    {
        sync::transport_timestamp ts;
        for (cmsghdr* c = CMSG_FIRSTHDR(&h); c != nullptr; c = CMSG_NXTHDR(&h, c))
        {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SO_TIMESTAMPING)
            {
                timespec t[3];
                std::memcpy(t, CMSG_DATA(c), sizeof t);
                ts.kind = sync::timestamp_kind::software;
                ts.value = nanoseconds{t[0].tv_sec * 1'000'000'000LL + t[0].tv_nsec};
                ts.uncertainty = nanoseconds{k_ts_uncertainty_ns};
            }
        }
        return ts;
    }

    sync::transport_timestamp tx_timestamp(int fd)
    {
        for (int tries = 0; tries < 20; ++tries)
        {
            pollfd p{fd, 0, 0};
            ::poll(&p, 1, 5);
            std::array<uint8_t, 256> buf{};
            std::array<uint8_t, 512> ctrl{};
            iovec v{buf.data(), buf.size()};
            msghdr h{};
            h.msg_iov = &v;
            h.msg_iovlen = 1;
            h.msg_control = ctrl.data();
            h.msg_controllen = ctrl.size();
            if (::recvmsg(fd, &h, MSG_ERRQUEUE | MSG_DONTWAIT) >= 0)
            {
                return stamp_from(h);
            }
        }
        return {};
    }

    void receive(int fd)
    {
        std::array<uint8_t, 1500> buf{};
        std::array<uint8_t, 512> ctrl{};
        sockaddr_in from{};
        iovec v{buf.data(), buf.size()};
        msghdr h{};
        h.msg_name = &from;
        h.msg_namelen = sizeof from;
        h.msg_iov = &v;
        h.msg_iovlen = 1;
        h.msg_control = ctrl.data();
        h.msg_controllen = ctrl.size();
        const ssize_t n = ::recvmsg(fd, &h, MSG_DONTWAIT);
        if (n <= 0 || m_observer == nullptr)
        {
            return;
        }
        sync::endpoint src;
        src.fam = sync::endpoint::family::ipv4;
        std::memcpy(src.address.data(), &from.sin_addr, 4);
        src.port = ntohs(from.sin_port);
        m_observer->on_receive(src, std::span<const uint8_t>{buf.data(), static_cast<size_t>(n)},
                               stamp_from(h));
    }

    void close_all()
    {
        for (int& fd : m_fd)
        {
            if (fd >= 0)
            {
                ::close(fd);
                fd = -1;
            }
        }
    }

    std::array<int, 2> m_fd{-1, -1};
    in_addr m_if_addr{};
    sync::transport_observer* m_observer{nullptr};
};

} // namespace chronos::ptp::interop
