// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file udp_transport.hpp
/// @brief sync::datagram_transport over a non-blocking POSIX UDP socket (IPv4 or IPv6).
///
/// Required platform capabilities: BSD sockets, poll(), getrandom() (Linux >= 3.17) for random
/// source ports, SO_TIMESTAMPNS for software receive timestamps and SO_TIMESTAMPING with
/// per-message control (Linux >= 4.13) for software transmit timestamps. Missing timestamp
/// support is detected at open() and reported through caps(); transfers still work.
///
/// Execution model (no threads owned): the integrator polls fd() for poll_events() and calls
/// service() from its network context; service() sends queued datagrams, drains receive and
/// error queues, applies transmit-timestamp timeouts and delivers every callback. send(),
/// cancel(), attach() and detach() may be called from any thread, including from inside a
/// callback. Callbacks run only inside service(), never concurrently with each other.
///
/// Contract details (see sync/transport.hpp):
/// * send() copies the payload into one of k_tx_depth slots and returns errc::would_block when
///   all are in use. The transmit attempt happens immediately when possible; completion is
///   always reported later, from service(), exactly once per accepted request.
/// * Requests that want a transmit timestamp are serialised: while one awaits its timestamp,
///   later requests stay queued, so each kernel timestamp is attributed unambiguously. If no
///   timestamp arrives within udp_config::tx_timestamp_timeout the request completes with
///   errc::ok and an invalid timestamp (the datagram was sent).
/// * cancel() of a request not yet handed to the kernel completes it with errc::cancelled and
///   nothing is transmitted. A request already handed to the kernel cannot be recalled; while it
///   awaits its timestamp cancel() still completes it with errc::cancelled (meaning: completion
///   abandoned, the datagram may be on the wire). Afterwards cancel() returns errc::not_found.
/// * detach() blocks until no callback is running (unless called from inside a callback on the
///   servicing thread, where it takes effect when that callback returns) and discards all
///   outstanding requests without completions, since there is no observer left to tell.
///
/// Timestamps: Linux reports software packet timestamps on CLOCK_REALTIME. They are converted
/// into the local monotonic domain by their age: local = local_now - (realtime_now - ts), where
/// local_now comes from the injected core::clock_reader (the timekeeper) or, without one, from
/// CLOCK_MONOTONIC_RAW. The uncertainty covers the sampling bracket plus a 500 ppm rate
/// difference over the age. A timestamp whose age is negative or above one second (a realtime
/// step in between) is reported as invalid rather than guessed.
///
/// Source ports: port_selection::randomised binds a port drawn uniformly from 1024-65535
/// (RFC 6056 section 3.2 range) with getrandom(), retrying a bounded number of times; call
/// rebind() for per-exchange randomisation as discussed in RFC 9109 section 4.
///
/// Validated: host loopback tests over IPv4 and IPv6 (label "platform"): send/receive with
/// software rx and tx timestamps checked against clock bracketing, queue bound, exactly-once
/// completion under cancellation, detach from inside a callback and from another thread while
/// servicing (TSan), randomised port binding.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"
#include "chronos/sync/transport.hpp"

#include <pthread.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace chronos::adapters::linux_host
{

enum class port_selection : uint8_t
{
    as_given,   ///< Bind udp_config::local.port (0 lets the kernel choose an ephemeral port).
    randomised, ///< Ignore local.port and bind a random port in 1024-65535.
};

struct udp_config
{
    /// Local address: family ipv4 or ipv6; all-zero address binds the wildcard address.
    sync::endpoint local{sync::endpoint::ipv4(0, 0, 0, 0, 0)};
    port_selection ports{port_selection::as_given};
    bool software_timestamps{true};
    /// Upper bound on accepted payload size (clamped to k_max_payload).
    uint16_t max_payload{1472};
    nanoseconds tx_timestamp_timeout{std::chrono::milliseconds{50}};
    /// Datagrams received per service() call; the rest wait for the next call.
    uint32_t max_rx_per_service{16};
    /// For ipv6 sockets: refuse IPv4-mapped traffic (IPV6_V6ONLY).
    bool ipv6_only{true};
};

struct udp_stats
{
    uint64_t tx_sent{0};
    uint64_t tx_failed{0};
    uint64_t tx_cancelled{0};
    uint64_t tx_timestamps{0};
    uint64_t tx_timestamp_timeouts{0};
    uint64_t rx_datagrams{0};
    uint64_t rx_truncated{0};
    uint64_t rx_unusable_timestamps{0};
    uint64_t stale_timestamps{0};
};

class udp_transport final : public sync::datagram_transport
{
public:
    static constexpr size_t k_tx_depth = 16;
    static constexpr size_t k_max_payload = 1472;
    static constexpr uint32_t k_port_attempts = 32;

    /// @param local_clock Domain for software timestamps (nullptr: CLOCK_MONOTONIC_RAW
    ///        nanoseconds). Must outlive this object.
    explicit udp_transport(const core::clock_reader* local_clock = nullptr) noexcept;
    /// @warning Precondition: no concurrent call into this object.
    ~udp_transport();

    udp_transport(const udp_transport&) = delete;
    udp_transport& operator=(const udp_transport&) = delete;

    // ── lifecycle ───────────────────────────────────────────────

    /// @brief Create, configure and bind the socket.
    /// @return errc::ok, errc::invalid_state (already open), errc::invalid_argument (bad
    ///         family), errc::busy (port in use / no random port found), errc::unavailable.
    [[nodiscard]] errc open(const udp_config& config) noexcept;
    /// @brief Close the socket; outstanding requests complete with errc::unavailable at the next
    ///        service() if an observer is attached.
    void close() noexcept;
    /// @brief Close and reopen with the same configuration (a new random port when randomised).
    [[nodiscard]] errc rebind() noexcept;

    [[nodiscard]] int fd() const noexcept;
    /// @brief poll() events the loop should wait for (POLLOUT only while datagrams are queued).
    [[nodiscard]] short poll_events() const noexcept;
    /// @brief Longest time the loop may sleep before calling service() (-1: until fd activity).
    [[nodiscard]] int poll_timeout_ms() const noexcept;
    [[nodiscard]] sync::endpoint local_endpoint() const noexcept;
    [[nodiscard]] udp_stats stats() const noexcept;

    /// @brief Do all pending work and deliver callbacks. Bounded by k_tx_depth sends and
    ///        max_rx_per_service receives.
    void service() noexcept;

    // ── datagram_transport ──────────────────────────────────────

    [[nodiscard]] sync::transport_caps caps() const noexcept override;
    [[nodiscard]] sync::transport_state state() const noexcept override;
    [[nodiscard]] errc attach(sync::transport_observer& observer) noexcept override;
    void detach() noexcept override;
    [[nodiscard]] errc send(const sync::tx_request& request) noexcept override;
    [[nodiscard]] errc cancel(uint32_t token) noexcept override;

private:
    enum class slot_state : uint8_t
    {
        free,
        queued,
        awaiting_timestamp,
        complete,
    };

    struct tx_slot
    {
        slot_state state{slot_state::free};
        bool want_timestamp{false};
        uint32_t token{0};
        uint32_t order{0};
        errc status{errc::ok};
        sync::transport_timestamp timestamp{};
        uint64_t timestamp_deadline_ns{0};
        uint32_t key_ts{0};
        uint32_t key_all{0};
        sync::endpoint destination{};
        uint16_t length{0};
        std::array<uint8_t, k_max_payload> data{};
    };

    /// What the kernel's SOF_TIMESTAMPING_OPT_ID key counts on this host.
    enum class key_mode : uint8_t
    {
        unknown,
        timestamped_only,
        all_datagrams,
    };

    struct completion
    {
        uint32_t token;
        errc status;
        sync::transport_timestamp timestamp;
    };

    class guard
    {
    public:
        explicit guard(pthread_mutex_t& m) noexcept;
        ~guard();
        guard(const guard&) = delete;
        guard& operator=(const guard&) = delete;

    private:
        pthread_mutex_t& m_mutex;
    };

    [[nodiscard]] errc open_locked() noexcept;
    void close_locked() noexcept;
    void flush_locked() noexcept;
    void drain_errqueue_locked() noexcept;
    void expire_timestamps_locked(uint64_t now_raw) noexcept;
    [[nodiscard]] tx_slot* oldest_queued_locked() noexcept;
    [[nodiscard]] tx_slot* awaiting_locked() noexcept;
    [[nodiscard]] sync::transport_timestamp convert(int64_t kernel_realtime_ns) const noexcept;
    [[nodiscard]] bool calling_from_callback() const noexcept;

    const core::clock_reader* m_local_clock;
    udp_config m_config{};
    sync::transport_caps m_caps{};
    std::atomic<int> m_fd{-1};
    std::atomic<sync::transport_state> m_state{sync::transport_state::unavailable};
    sync::endpoint m_bound{};
    sync::transport_observer* m_observer{nullptr};
    bool m_state_notify{false};
    uint32_t m_next_order{0};
    uint32_t m_next_tskey_ts{0};
    uint32_t m_next_tskey_all{0};
    key_mode m_key_mode{key_mode::unknown};
    udp_stats m_stats{};
    std::array<tx_slot, k_tx_depth> m_slots{};
    std::array<uint8_t, 2048> m_rx_buffer{};
    // Lock order: m_service before m_mutex. m_service serialises service() and makes detach()
    // wait for running callbacks; m_mutex guards everything else and is never held across a
    // callback.
    mutable pthread_mutex_t m_mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_t m_service = PTHREAD_MUTEX_INITIALIZER;
    std::atomic<bool> m_in_service{false};
    std::atomic<pthread_t> m_service_thread{};
};

} // namespace chronos::adapters::linux_host
