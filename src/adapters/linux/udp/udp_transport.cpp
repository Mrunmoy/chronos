// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/linux/udp_transport.hpp"

#include "chronos/adapters/linux/posix_clocksource.hpp"

#include <linux/errqueue.h>
#include <linux/net_tstamp.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace chronos::adapters::linux_host
{
namespace
{

constexpr int64_t k_ns_per_s = 1'000'000'000;
constexpr size_t k_control_bytes = 256;
constexpr uint16_t k_ipv4_max_payload = 1472; // 1500 - 20 (IPv4) - 8 (UDP)
constexpr uint16_t k_ipv6_max_payload = 1452; // 1500 - 40 (IPv6) - 8 (UDP)
constexpr uint32_t k_errqueue_batch = 32;

int64_t realtime_ns() noexcept
{
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (static_cast<int64_t>(ts.tv_sec) * k_ns_per_s) + ts.tv_nsec;
}

int64_t to_ns(const timespec& ts) noexcept
{
    return (static_cast<int64_t>(ts.tv_sec) * k_ns_per_s) + ts.tv_nsec;
}

/// Build a socket address for @p e on a socket of family @p af.
socklen_t to_sockaddr(const sync::endpoint& e, int af, sockaddr_storage& out) noexcept
{
    out = sockaddr_storage{};
    if (af == AF_INET && e.fam == sync::endpoint::family::ipv4)
    {
        auto* sin = reinterpret_cast<sockaddr_in*>(&out);
        sin->sin_family = AF_INET;
        sin->sin_port = htons(e.port);
        std::memcpy(&sin->sin_addr, e.address.data(), 4);
        return sizeof(sockaddr_in);
    }
    if (af == AF_INET6)
    {
        auto* sin6 = reinterpret_cast<sockaddr_in6*>(&out);
        sin6->sin6_family = AF_INET6;
        sin6->sin6_port = htons(e.port);
        if (e.fam == sync::endpoint::family::ipv6)
        {
            std::memcpy(&sin6->sin6_addr, e.address.data(), 16);
            sin6->sin6_scope_id = e.scope_id;
            return sizeof(sockaddr_in6);
        }
        if (e.fam == sync::endpoint::family::ipv4)
        {
            // IPv4-mapped (::ffff:a.b.c.d) for dual-stack sockets.
            uint8_t* a = reinterpret_cast<uint8_t*>(&sin6->sin6_addr);
            a[10] = 0xFFU;
            a[11] = 0xFFU;
            std::memcpy(a + 12, e.address.data(), 4);
            return sizeof(sockaddr_in6);
        }
    }
    return 0;
}

sync::endpoint from_sockaddr(const sockaddr_storage& in) noexcept
{
    sync::endpoint e;
    if (in.ss_family == AF_INET)
    {
        const auto* sin = reinterpret_cast<const sockaddr_in*>(&in);
        e.fam = sync::endpoint::family::ipv4;
        std::memcpy(e.address.data(), &sin->sin_addr, 4);
        e.port = ntohs(sin->sin_port);
    }
    else if (in.ss_family == AF_INET6)
    {
        const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(&in);
        const auto* a = reinterpret_cast<const uint8_t*>(&sin6->sin6_addr);
        static constexpr std::array<uint8_t, 12> k_mapped{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
        e.port = ntohs(sin6->sin6_port);
        if (std::memcmp(a, k_mapped.data(), k_mapped.size()) == 0)
        {
            e.fam = sync::endpoint::family::ipv4;
            std::memcpy(e.address.data(), a + 12, 4);
        }
        else
        {
            e.fam = sync::endpoint::family::ipv6;
            std::memcpy(e.address.data(), a, 16);
            e.scope_id = sin6->sin6_scope_id;
        }
    }
    return e;
}

errc map_send_errno(int err) noexcept
{
    switch (err)
    {
    case EMSGSIZE:
    case EINVAL:
    case EAFNOSUPPORT:
        return errc::invalid_argument;
    case EACCES:
    case EPERM:
        return errc::rejected;
    default:
        return errc::unavailable;
    }
}

} // namespace

// ── guard ───────────────────────────────────────────────────────

udp_transport::guard::guard(pthread_mutex_t& m) noexcept
    : m_mutex(m)
{
    if (pthread_mutex_lock(&m_mutex) != 0)
    {
        std::abort();
    }
}

udp_transport::guard::~guard()
{
    if (pthread_mutex_unlock(&m_mutex) != 0)
    {
        std::abort();
    }
}

// ── lifecycle ───────────────────────────────────────────────────

udp_transport::udp_transport(const core::clock_reader* local_clock) noexcept
    : m_local_clock(local_clock)
{
}

udp_transport::~udp_transport()
{
    {
        guard g(m_mutex);
        close_locked();
    }
    pthread_mutex_destroy(&m_mutex);
    pthread_mutex_destroy(&m_service);
}

errc udp_transport::open(const udp_config& config) noexcept
{
    guard g(m_mutex);
    if (m_fd.load(std::memory_order_relaxed) >= 0)
    {
        return errc::invalid_state;
    }
    m_config = config;
    return open_locked();
}

errc udp_transport::open_locked() noexcept
{
    const bool v6 = m_config.local.fam == sync::endpoint::family::ipv6;
    if (!v6 && m_config.local.fam != sync::endpoint::family::ipv4)
    {
        return errc::invalid_argument;
    }
    const int af = v6 ? AF_INET6 : AF_INET;
    const int fd = ::socket(af, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        return errc::unavailable;
    }
    int one = 1;
    if (v6)
    {
        int v6only = m_config.ipv6_only ? 1 : 0;
        if (setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) != 0)
        {
            ::close(fd);
            return errc::unavailable;
        }
    }

    m_caps = sync::transport_caps{};
    m_caps.max_payload = std::min<uint16_t>(
        {m_config.max_payload, static_cast<uint16_t>(k_max_payload), v6 ? k_ipv6_max_payload : k_ipv4_max_payload});
    if (m_config.software_timestamps)
    {
        // Reporting flags are socket-wide; transmit timestamps are requested per message with a
        // SO_TIMESTAMPING control message so only datagrams that asked produce one.
        const uint32_t flags = SOF_TIMESTAMPING_SOFTWARE | SOF_TIMESTAMPING_RX_SOFTWARE |
                               SOF_TIMESTAMPING_OPT_ID | SOF_TIMESTAMPING_OPT_TSONLY;
        m_caps.software_tx_timestamps =
            setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPING, &flags, sizeof(flags)) == 0;
        m_caps.software_rx_timestamps =
            setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPNS, &one, sizeof(one)) == 0;
    }

    sockaddr_storage addr{};
    sync::endpoint local = m_config.local;
    bool bound = false;
    const uint32_t attempts = (m_config.ports == port_selection::randomised) ? k_port_attempts : 1U;
    for (uint32_t i = 0; i < attempts && !bound; ++i)
    {
        if (m_config.ports == port_selection::randomised)
        {
            uint16_t r = 0;
            if (getrandom(&r, sizeof(r), GRND_NONBLOCK) != static_cast<ssize_t>(sizeof(r)))
            {
                break;
            }
            // Uniform over 1024..65535 (64512 values) by rejection of the top 1024 values.
            if (r < 1024U)
            {
                continue;
            }
            local.port = r;
        }
        const socklen_t len = to_sockaddr(local, af, addr);
        bound = ::bind(fd, reinterpret_cast<const sockaddr*>(&addr), len) == 0;
        if (!bound && errno != EADDRINUSE && errno != EACCES)
        {
            break;
        }
    }
    if (!bound)
    {
        ::close(fd);
        return errc::busy;
    }
    socklen_t alen = sizeof(addr);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &alen) != 0)
    {
        ::close(fd);
        return errc::unavailable;
    }
    m_bound = from_sockaddr(addr);
    m_next_tskey_ts = 0;
    m_next_tskey_all = 0;
    m_key_mode = key_mode::unknown;
    m_fd.store(fd, std::memory_order_release);
    m_state.store(sync::transport_state::available, std::memory_order_release);
    m_state_notify = true;
    return errc::ok;
}

void udp_transport::close() noexcept
{
    guard g(m_mutex);
    close_locked();
}

void udp_transport::close_locked() noexcept
{
    const int fd = m_fd.exchange(-1, std::memory_order_acq_rel);
    if (fd < 0)
    {
        return;
    }
    ::close(fd);
    m_state.store(sync::transport_state::unavailable, std::memory_order_release);
    m_state_notify = true;
    for (tx_slot& s : m_slots)
    {
        if (s.state == slot_state::queued || s.state == slot_state::awaiting_timestamp)
        {
            s.state = slot_state::complete;
            s.status = errc::unavailable;
            s.timestamp = {};
        }
    }
}

errc udp_transport::rebind() noexcept
{
    guard g(m_mutex);
    close_locked();
    return open_locked();
}

int udp_transport::fd() const noexcept
{
    return m_fd.load(std::memory_order_acquire);
}

short udp_transport::poll_events() const noexcept
{
    guard g(m_mutex);
    short ev = POLLIN;
    for (const tx_slot& s : m_slots)
    {
        if (s.state == slot_state::queued)
        {
            ev = static_cast<short>(ev | POLLOUT);
            break;
        }
    }
    return ev;
}

int udp_transport::poll_timeout_ms() const noexcept
{
    guard g(m_mutex);
    int timeout = -1;
    const uint64_t now = read_clock_ns(posix_clock::monotonic_raw);
    for (const tx_slot& s : m_slots)
    {
        if (s.state == slot_state::complete)
        {
            return 0;
        }
        if (s.state == slot_state::awaiting_timestamp)
        {
            const uint64_t left = (s.timestamp_deadline_ns > now) ? s.timestamp_deadline_ns - now : 0U;
            const int ms = static_cast<int>((left + 999'999U) / 1'000'000U);
            timeout = (timeout < 0) ? ms : std::min(timeout, ms);
        }
    }
    return timeout;
}

sync::endpoint udp_transport::local_endpoint() const noexcept
{
    guard g(m_mutex);
    return m_bound;
}

udp_stats udp_transport::stats() const noexcept
{
    guard g(m_mutex);
    return m_stats;
}

// ── datagram_transport ──────────────────────────────────────────

sync::transport_caps udp_transport::caps() const noexcept
{
    guard g(m_mutex);
    return m_caps;
}

sync::transport_state udp_transport::state() const noexcept
{
    return m_state.load(std::memory_order_acquire);
}

errc udp_transport::attach(sync::transport_observer& observer) noexcept
{
    guard g(m_mutex);
    if (m_observer != nullptr && m_observer != &observer)
    {
        return errc::busy;
    }
    m_observer = &observer;
    m_state_notify = true;
    return errc::ok;
}

bool udp_transport::calling_from_callback() const noexcept
{
    return m_in_service.load(std::memory_order_acquire) &&
           pthread_equal(m_service_thread.load(std::memory_order_acquire), pthread_self()) != 0;
}

void udp_transport::detach() noexcept
{
    const bool nested = calling_from_callback();
    if (!nested && pthread_mutex_lock(&m_service) != 0)
    {
        std::abort();
    }
    {
        guard g(m_mutex);
        m_observer = nullptr;
        for (tx_slot& s : m_slots)
        {
            s.state = slot_state::free;
        }
    }
    if (!nested && pthread_mutex_unlock(&m_service) != 0)
    {
        std::abort();
    }
}

errc udp_transport::send(const sync::tx_request& request) noexcept
{
    guard g(m_mutex);
    if (m_observer == nullptr)
    {
        return errc::invalid_state;
    }
    if (m_fd.load(std::memory_order_relaxed) < 0)
    {
        return errc::unavailable;
    }
    const bool v6 = m_config.local.fam == sync::endpoint::family::ipv6;
    const bool family_ok =
        (request.destination.fam == sync::endpoint::family::ipv4 && (!v6 || !m_config.ipv6_only)) ||
        (request.destination.fam == sync::endpoint::family::ipv6 && v6);
    if (!family_ok || request.destination.port == 0U || request.payload.size() > m_caps.max_payload)
    {
        return errc::invalid_argument;
    }
    tx_slot* slot = nullptr;
    for (tx_slot& s : m_slots)
    {
        if (s.state == slot_state::free)
        {
            slot = &s;
            break;
        }
    }
    if (slot == nullptr)
    {
        return errc::would_block;
    }
    slot->state = slot_state::queued;
    slot->want_timestamp = request.want_tx_timestamp;
    slot->token = request.token;
    slot->order = m_next_order++;
    slot->status = errc::ok;
    slot->timestamp = {};
    slot->destination = request.destination;
    slot->length = static_cast<uint16_t>(request.payload.size());
    if (!request.payload.empty())
    {
        std::memcpy(slot->data.data(), request.payload.data(), request.payload.size());
    }
    flush_locked();
    return errc::ok;
}

errc udp_transport::cancel(uint32_t token) noexcept
{
    guard g(m_mutex);
    tx_slot* match = nullptr;
    for (tx_slot& s : m_slots)
    {
        if (s.token == token && (s.state == slot_state::queued || s.state == slot_state::awaiting_timestamp) &&
            (match == nullptr || static_cast<int32_t>(s.order - match->order) < 0))
        {
            match = &s;
        }
    }
    if (match == nullptr)
    {
        return errc::not_found;
    }
    match->state = slot_state::complete;
    match->status = errc::cancelled;
    match->timestamp = {};
    ++m_stats.tx_cancelled;
    return errc::ok;
}

// ── internals ───────────────────────────────────────────────────

udp_transport::tx_slot* udp_transport::oldest_queued_locked() noexcept
{
    tx_slot* oldest = nullptr;
    for (tx_slot& s : m_slots)
    {
        if (s.state == slot_state::queued &&
            (oldest == nullptr || static_cast<int32_t>(s.order - oldest->order) < 0))
        {
            oldest = &s;
        }
    }
    return oldest;
}

udp_transport::tx_slot* udp_transport::awaiting_locked() noexcept
{
    for (tx_slot& s : m_slots)
    {
        if (s.state == slot_state::awaiting_timestamp)
        {
            return &s;
        }
    }
    return nullptr;
}

void udp_transport::flush_locked() noexcept
{
    const int fd = m_fd.load(std::memory_order_relaxed);
    for (size_t i = 0; i < k_tx_depth; ++i)
    {
        tx_slot* s = oldest_queued_locked();
        if (s == nullptr)
        {
            return;
        }
        const bool want_ts = s->want_timestamp && m_caps.software_tx_timestamps;
        if (want_ts && awaiting_locked() != nullptr)
        {
            return; // one timestamped datagram in flight at a time (unambiguous attribution)
        }
        if (fd < 0)
        {
            s->state = slot_state::complete;
            s->status = errc::unavailable;
            continue;
        }
        sockaddr_storage addr{};
        const int af = (m_config.local.fam == sync::endpoint::family::ipv6) ? AF_INET6 : AF_INET;
        const socklen_t alen = to_sockaddr(s->destination, af, addr);
        iovec iov{s->data.data(), s->length};
        alignas(cmsghdr) std::array<uint8_t, CMSG_SPACE(sizeof(uint32_t))> control{};
        msghdr msg{};
        msg.msg_name = &addr;
        msg.msg_namelen = alen;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        if (want_ts)
        {
            msg.msg_control = control.data();
            msg.msg_controllen = control.size();
            cmsghdr* c = CMSG_FIRSTHDR(&msg);
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SO_TIMESTAMPING;
            c->cmsg_len = CMSG_LEN(sizeof(uint32_t));
            const uint32_t record = SOF_TIMESTAMPING_TX_SOFTWARE;
            std::memcpy(CMSG_DATA(c), &record, sizeof(record));
        }
        ssize_t n = -1;
        do
        {
            n = ::sendmsg(fd, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
        } while (n < 0 && errno == EINTR);
        if (n < 0)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS)
            {
                return; // retried from service() when writable
            }
            s->state = slot_state::complete;
            s->status = map_send_errno(errno);
            ++m_stats.tx_failed;
            continue;
        }
        ++m_stats.tx_sent;
        const uint32_t key_all = m_next_tskey_all++;
        if (want_ts)
        {
            s->state = slot_state::awaiting_timestamp;
            s->key_ts = m_next_tskey_ts++;
            s->key_all = key_all;
            const auto timeout = static_cast<uint64_t>(std::max<int64_t>(m_config.tx_timestamp_timeout.count(), 0));
            s->timestamp_deadline_ns = read_clock_ns(posix_clock::monotonic_raw) + timeout;
        }
        else
        {
            s->state = slot_state::complete;
            s->status = errc::ok;
        }
    }
}

void udp_transport::drain_errqueue_locked() noexcept
{
    const int fd = m_fd.load(std::memory_order_relaxed);
    if (fd < 0 || !m_caps.software_tx_timestamps)
    {
        return;
    }
    for (uint32_t i = 0; i < k_errqueue_batch; ++i)
    {
        alignas(cmsghdr) std::array<uint8_t, k_control_bytes> control{};
        std::array<uint8_t, 64> scratch{};
        iovec iov{scratch.data(), scratch.size()};
        msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control.data();
        msg.msg_controllen = control.size();
        if (::recvmsg(fd, &msg, MSG_ERRQUEUE | MSG_DONTWAIT) < 0)
        {
            return;
        }
        const scm_timestamping* tss = nullptr;
        const sock_extended_err* ee = nullptr;
        for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c != nullptr; c = CMSG_NXTHDR(&msg, c))
        {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_TIMESTAMPING)
            {
                tss = reinterpret_cast<const scm_timestamping*>(CMSG_DATA(c));
            }
            else if ((c->cmsg_level == SOL_IP && c->cmsg_type == IP_RECVERR) ||
                     (c->cmsg_level == SOL_IPV6 && c->cmsg_type == IPV6_RECVERR))
            {
                ee = reinterpret_cast<const sock_extended_err*>(CMSG_DATA(c));
            }
        }
        if (tss == nullptr || ee == nullptr || ee->ee_origin != SO_EE_ORIGIN_TIMESTAMPING ||
            ee->ee_info != SCM_TSTAMP_SND)
        {
            continue;
        }
        timespec ts_copy{};
        std::memcpy(&ts_copy, &tss->ts[0], sizeof(ts_copy));
        uint32_t id = 0;
        std::memcpy(&id, &ee->ee_data, sizeof(id));
        tx_slot* s = awaiting_locked();
        // Kernels differ in what the OPT_ID key counts (every datagram on older kernels, only
        // timestamped ones on newer). The first match fixes the mode; anything else is a late
        // report for a request that already timed out.
        bool match = false;
        if (s != nullptr)
        {
            const bool ts_match = id == s->key_ts && m_key_mode != key_mode::all_datagrams;
            const bool all_match = id == s->key_all && m_key_mode != key_mode::timestamped_only;
            if (ts_match && !all_match)
            {
                m_key_mode = key_mode::timestamped_only;
            }
            else if (all_match && !ts_match)
            {
                m_key_mode = key_mode::all_datagrams;
            }
            match = ts_match || all_match;
        }
        if (!match)
        {
            ++m_stats.stale_timestamps;
            continue;
        }
        s->state = slot_state::complete;
        s->status = errc::ok;
        s->timestamp = convert(to_ns(ts_copy));
        if (s->timestamp.valid())
        {
            ++m_stats.tx_timestamps;
        }
    }
}

void udp_transport::expire_timestamps_locked(uint64_t now_raw) noexcept
{
    for (tx_slot& s : m_slots)
    {
        if (s.state == slot_state::awaiting_timestamp && now_raw >= s.timestamp_deadline_ns)
        {
            s.state = slot_state::complete;
            s.status = errc::ok;
            s.timestamp = {};
            ++m_stats.tx_timestamp_timeouts;
        }
    }
}

sync::transport_timestamp udp_transport::convert(int64_t kernel_realtime_ns) const noexcept
{
    const int64_t r1 = realtime_ns();
    const int64_t local = (m_local_clock != nullptr)
                              ? m_local_clock->monotonic_now().time_since_epoch().count()
                              : static_cast<int64_t>(read_clock_ns(posix_clock::monotonic_raw));
    const int64_t r2 = realtime_ns();
    const int64_t half_bracket = ((r2 - r1) / 2) + 1;
    int64_t age = (r1 + ((r2 - r1) / 2)) - kernel_realtime_ns;
    sync::transport_timestamp out;
    if (age < -half_bracket || age > k_ns_per_s || kernel_realtime_ns <= 0)
    {
        return out; // realtime stepped between capture and conversion
    }
    age = std::max<int64_t>(age, 0);
    out.kind = sync::timestamp_kind::software;
    out.value = nanoseconds{local - age};
    // Rate mismatch between CLOCK_REALTIME and the local clock: bounded by 500 ppm.
    out.uncertainty = nanoseconds{half_bracket + (age / 2000) + 1};
    return out;
}

void udp_transport::service() noexcept
{
    if (pthread_mutex_lock(&m_service) != 0)
    {
        std::abort();
    }
    m_service_thread.store(pthread_self(), std::memory_order_release);
    m_in_service.store(true, std::memory_order_release);

    std::array<completion, k_tx_depth> done{};
    size_t n_done = 0;
    bool notify = false;
    sync::transport_state st = sync::transport_state::unavailable;
    {
        guard g(m_mutex);
        drain_errqueue_locked();
        expire_timestamps_locked(read_clock_ns(posix_clock::monotonic_raw));
        flush_locked();
        // Completions in submission order.
        for (;;)
        {
            tx_slot* next = nullptr;
            for (tx_slot& s : m_slots)
            {
                if (s.state == slot_state::complete &&
                    (next == nullptr || static_cast<int32_t>(s.order - next->order) < 0))
                {
                    next = &s;
                }
            }
            if (next == nullptr)
            {
                break;
            }
            if (m_observer != nullptr)
            {
                done[n_done++] = completion{next->token, next->status, next->timestamp};
            }
            next->state = slot_state::free;
        }
        notify = m_state_notify && m_observer != nullptr;
        m_state_notify = m_state_notify && !notify;
        st = m_state.load(std::memory_order_relaxed);
    }

    // Each callback re-checks the observer: one callback may detach (or re-attach) for the rest.
    auto current_observer = [this]() noexcept {
        guard g(m_mutex);
        return m_observer;
    };
    if (notify)
    {
        if (sync::transport_observer* o = current_observer())
        {
            o->on_transport_state(st);
        }
    }
    for (size_t i = 0; i < n_done; ++i)
    {
        if (sync::transport_observer* o = current_observer())
        {
            o->on_tx_complete(done[i].token, done[i].status, done[i].timestamp);
        }
    }

    for (uint32_t i = 0; i < m_config.max_rx_per_service; ++i)
    {
        sockaddr_storage from{};
        alignas(cmsghdr) std::array<uint8_t, k_control_bytes> control{};
        iovec iov{m_rx_buffer.data(), m_rx_buffer.size()};
        msghdr msg{};
        msg.msg_name = &from;
        msg.msg_namelen = sizeof(from);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control.data();
        msg.msg_controllen = control.size();
        ssize_t n = -1;
        sync::transport_observer* o = nullptr;
        {
            // Held across recvmsg so close()/rebind() cannot recycle the descriptor under us.
            guard g(m_mutex);
            const int fd = m_fd.load(std::memory_order_relaxed);
            if (fd < 0)
            {
                break;
            }
            n = ::recvmsg(fd, &msg, MSG_DONTWAIT);
            o = m_observer;
        }
        if (n < 0)
        {
            break;
        }
        sync::transport_timestamp rx{};
        for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c != nullptr; c = CMSG_NXTHDR(&msg, c))
        {
            if (c->cmsg_level != SOL_SOCKET)
            {
                continue;
            }
            timespec ts{};
            if (c->cmsg_type == SCM_TIMESTAMPNS)
            {
                std::memcpy(&ts, CMSG_DATA(c), sizeof(ts));
            }
            else if (c->cmsg_type == SCM_TIMESTAMPING && !rx.valid())
            {
                std::memcpy(&ts, CMSG_DATA(c), sizeof(ts)); // ts[0]: software
            }
            else
            {
                continue;
            }
            if (to_ns(ts) != 0)
            {
                rx = convert(to_ns(ts));
            }
        }
        {
            guard g(m_mutex);
            ++m_stats.rx_datagrams;
            if ((msg.msg_flags & MSG_TRUNC) != 0)
            {
                ++m_stats.rx_truncated;
            }
            if (m_caps.software_rx_timestamps && !rx.valid())
            {
                ++m_stats.rx_unusable_timestamps;
            }
        }
        if ((msg.msg_flags & MSG_TRUNC) != 0 || o == nullptr)
        {
            continue; // truncated datagrams are never delivered as if complete
        }
        if ((o = current_observer()) != nullptr)
        {
            o->on_receive(from_sockaddr(from),
                          std::span<const uint8_t>(m_rx_buffer.data(), static_cast<size_t>(n)), rx);
        }
    }

    m_in_service.store(false, std::memory_order_release);
    if (pthread_mutex_unlock(&m_service) != 0)
    {
        std::abort();
    }
}

} // namespace chronos::adapters::linux_host
