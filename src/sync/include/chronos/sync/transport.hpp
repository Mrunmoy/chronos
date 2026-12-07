// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file transport.hpp
/// @brief Pluggable datagram transport for time-synchronisation protocols.
///
/// Chronos implements protocol logic only; a transport adapter (Charon, lwIP, Linux sockets,
/// raw Ethernet, a radio or UART link, the simulator) moves bytes and timestamps.
///
/// Contracts:
/// * Ownership: send() copies the payload before returning; receive payloads are valid only for
///   the duration of on_receive().
/// * Honesty: send() returns errc::ok only when the request was accepted; every accepted
///   request later produces exactly one on_tx_complete() with its final status. A message the
///   transport drops is reported as an error, never as success.
/// * Boundedness: transports never queue unboundedly; a full queue returns errc::would_block,
///   an absent link returns errc::unavailable.
/// * Lifetime: at most one observer is attached. detach() returns only once no callback into
///   the observer is executing and none will be started; after that the observer may be
///   destroyed. Callbacks to one observer are never concurrent with each other.
/// * Context: callbacks are never invoked from hard interrupt context.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace chronos::sync
{

/// @brief Transport-neutral endpoint address.
struct endpoint
{
    enum class family : uint8_t
    {
        none,
        ipv4,     ///< address[0..3], port.
        ipv6,     ///< address[0..15], port, scope_id.
        ethernet, ///< address[0..5] MAC, port = EtherType.
        custom,   ///< Transport-defined.
    };

    family fam{family::none};
    std::array<uint8_t, 16> address{};
    uint16_t port{0};
    uint32_t scope_id{0};

    [[nodiscard]] constexpr bool operator==(const endpoint&) const noexcept = default;

    [[nodiscard]] static constexpr endpoint ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d,
                                                 uint16_t port_number) noexcept
    {
        endpoint e;
        e.fam = family::ipv4;
        e.address[0] = a;
        e.address[1] = b;
        e.address[2] = c;
        e.address[3] = d;
        e.port = port_number;
        return e;
    }
};

/// @brief Origin and domain of a packet timestamp.
enum class timestamp_kind : uint8_t
{
    none,     ///< Not available.
    software, ///< Taken by software in the local monotonic domain.
    hardware, ///< Latched by hardware in the domain of hardware clock @ref transport_timestamp::hw_clock.
};

/// @brief Packet timestamp. Software timestamps are local monotonic nanoseconds; hardware
///        timestamps are nanoseconds in a hardware clock domain that must be correlated with the
///        local timeline before use.
struct transport_timestamp
{
    timestamp_kind kind{timestamp_kind::none};
    uint8_t hw_clock{0};
    nanoseconds value{0};
    nanoseconds uncertainty{0};

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return kind != timestamp_kind::none;
    }
};

enum class transport_state : uint8_t
{
    unavailable, ///< No link/route/interface. Sends fail fast with errc::unavailable.
    available,
    failed, ///< Persistent failure reported by the adapter.
};

struct tx_request
{
    endpoint destination{};
    std::span<const uint8_t> payload{};
    uint32_t token{0};               ///< Caller correlation value echoed in on_tx_complete.
    bool want_tx_timestamp{false};   ///< Request a transmit timestamp in on_tx_complete.
};

/// @brief Transport capabilities.
struct transport_caps
{
    uint16_t max_payload{0};
    bool software_rx_timestamps{false};
    bool software_tx_timestamps{false};
    bool hardware_rx_timestamps{false};
    bool hardware_tx_timestamps{false};
    bool multicast{false};
};

class transport_observer
{
public:
    virtual void on_transport_state(transport_state state) noexcept = 0;
    virtual void on_receive(const endpoint& source, std::span<const uint8_t> payload,
                            const transport_timestamp& rx_time) noexcept = 0;
    virtual void on_tx_complete(uint32_t token, errc status,
                                const transport_timestamp& tx_time) noexcept = 0;

protected:
    ~transport_observer() = default;
};

class datagram_transport
{
public:
    [[nodiscard]] virtual transport_caps caps() const noexcept = 0;
    [[nodiscard]] virtual transport_state state() const noexcept = 0;

    /// @return errc::ok or errc::busy if another observer is attached.
    [[nodiscard]] virtual errc attach(transport_observer& observer) noexcept = 0;
    /// @brief Detach the current observer (see lifetime contract above). Idempotent.
    virtual void detach() noexcept = 0;

    /// @return errc::ok (accepted; completion follows), errc::unavailable, errc::would_block,
    ///         errc::invalid_argument (payload too large / bad endpoint), errc::invalid_state
    ///         (no observer attached).
    [[nodiscard]] virtual errc send(const tx_request& request) noexcept = 0;

    /// @brief Cancel an accepted, not yet completed request; completion reports errc::cancelled.
    /// @return errc::ok or errc::not_found when already completed.
    [[nodiscard]] virtual errc cancel(uint32_t token) noexcept = 0;

protected:
    ~datagram_transport() = default;
};

/// @brief Transport for builds or moments with no network: always unavailable, never queues.
class null_transport final : public datagram_transport
{
public:
    [[nodiscard]] transport_caps caps() const noexcept override
    {
        return {};
    }
    [[nodiscard]] transport_state state() const noexcept override
    {
        return transport_state::unavailable;
    }
    [[nodiscard]] errc attach(transport_observer& observer) noexcept override
    {
        if (m_observer != nullptr && m_observer != &observer)
        {
            return errc::busy;
        }
        m_observer = &observer;
        return errc::ok;
    }
    void detach() noexcept override
    {
        m_observer = nullptr;
    }
    [[nodiscard]] errc send(const tx_request& /*request*/) noexcept override
    {
        return errc::unavailable;
    }
    [[nodiscard]] errc cancel(uint32_t /*token*/) noexcept override
    {
        return errc::not_found;
    }

private:
    transport_observer* m_observer{nullptr};
};

} // namespace chronos::sync
