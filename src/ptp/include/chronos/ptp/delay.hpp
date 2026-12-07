// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file delay.hpp
/// @brief Offset and path-delay arithmetic with explicit uncertainty, a bounded median filter
///        and the peer-delay (Pdelay) initiator as a separable component.
///
/// Formulas derived from linuxptp (git 227bbd4) port.c port_synchronize/process_delay_resp/
/// port_peer_delay and tsproc.c get_raw_delay/tsproc_update_offset; not verified against IEEE
/// 1588 text:
/// * t1c = t1 + c_sync (+ c_follow_up for two-step);  t4c = t4 - c_delay_resp
/// * E2E mean path delay  = ((t2 - t3) + (t4c - t1c)) / 2
/// * offset from master   = t2 - t1c - mean path delay
/// * P2P link delay (1588 form, rate ratio 1) = ((t4 - t1) - (t3c - t2)) / 2 with
///   t3c = t3 + c_resp + c_resp_fup; for a one-step response t2 = t3 = 0.
/// linuxptp scales (t2 - t3) by a measured rate ratio; Chronos uses ratio 1 and instead adds
/// |t3 - t2| * frequency tolerance / 2 to the uncertainty.
///
/// Times named t1/t4 (E2E) and t2/t3 (P2P) are in the remote clock's timescale; the others are
/// local monotonic instants. Uncertainty values are half-width bounds.

#pragma once

#include "chronos/ptp/message.hpp"
#include "chronos/ptp/types.hpp"

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <array>
#include <cstdint>

namespace chronos::ptp
{

using local_timestamp = chronos::timestamp<monotonic_domain>;

/// @brief Matched Sync (+ Follow_Up) measurement.
struct sync_sample
{
    nanoseconds t1{0};           ///< originTimestamp / preciseOriginTimestamp (remote timescale).
    time_interval correction{};  ///< Sum of Sync and Follow_Up correctionFields.
    local_timestamp t2{};        ///< Local receive instant of the Sync.
    uint16_t sequence_id{0};
};

/// @brief Mean path delay with its uncertainty.
struct path_delay
{
    nanoseconds mean{0};
    nanoseconds uncertainty{0};
};

/// @brief Master time at a local instant.
struct master_time_sample
{
    monotonic_time local{};
    nanoseconds master{0};       ///< Remote timescale nanoseconds at @ref local.
    nanoseconds uncertainty{0};
};

/// @brief |a| * ppb / 1e9 rounded up, saturating.
[[nodiscard]] nanoseconds scale_by_ppb(nanoseconds a, uint32_t ppb) noexcept;

/// @brief E2E mean path delay from a Sync sample and the Delay_Req/Delay_Resp pair.
/// @param t3 Local transmit instant of the Delay_Req.
/// @param t4 receiveTimestamp of the Delay_Resp (remote timescale).
/// @param c_resp correctionField of the Delay_Resp.
/// @param frequency_tolerance_ppb Bound on the local-vs-master rate difference.
/// @return errc::overflow, or errc::rejected when the delay is negative by more than its
///         uncertainty (a negative delay within its uncertainty is clamped to zero).
[[nodiscard]] result<path_delay> e2e_path_delay(const sync_sample& sync, const local_timestamp& t3,
                                                nanoseconds t4, time_interval c_resp,
                                                uint32_t frequency_tolerance_ppb) noexcept;

/// @brief Peer link delay ((t4 - t1) - (t3 - t2) - c) / 2 with the same clamping rules.
/// @param t2,t3 Responder's receive/transmit times (0 for a one-step response).
/// @param c Sum of the response and response-follow-up correctionFields.
[[nodiscard]] result<path_delay> peer_link_delay(const local_timestamp& t1, nanoseconds t2,
                                                 nanoseconds t3, const local_timestamp& t4,
                                                 time_interval c,
                                                 uint32_t frequency_tolerance_ppb) noexcept;

/// @brief Master time at the Sync receive instant: t1c + mean path delay.
/// @param asymmetry_bound Bound on |one-way delay - mean path delay|; pass a negative value to
///        use the mean path delay itself (worst case when one direction may be near zero).
[[nodiscard]] result<master_time_sample> master_time_at_receive(const sync_sample& sync,
                                                                const path_delay& delay,
                                                                nanoseconds asymmetry_bound) noexcept;

// ── median filter ───────────────────────────────────────────────

/// @brief Moving median over the last @ref length() delay samples (linuxptp's default delay
///        filter is a moving median). The reported uncertainty is that of the median sample.
class delay_median_filter
{
public:
    static constexpr size_t k_capacity = 16;

    /// @param length 1..k_capacity (clamped).
    explicit delay_median_filter(size_t length = 1) noexcept;

    void reset() noexcept;
    void push(const path_delay& d) noexcept;
    [[nodiscard]] bool empty() const noexcept
    {
        return m_count == 0;
    }
    [[nodiscard]] size_t length() const noexcept
    {
        return m_length;
    }
    /// @warning Precondition: !empty().
    [[nodiscard]] path_delay value() const noexcept;

private:
    std::array<path_delay, k_capacity> m_ring{};
    size_t m_length{1};
    size_t m_count{0};
    size_t m_next{0};
};

// ── peer delay initiator ────────────────────────────────────────

/// @brief Pdelay_Req initiator state for one link, independent of transport and port state.
///
/// Matching rules derived from linuxptp port.c port_peer_delay/process_pdelay_resp*: the
/// response and follow-up must carry our port as requestingPortIdentity and the request's
/// sequenceId, the follow-up must come from the responder that sent the response, and
/// only the newest outstanding request is matched (an older one is abandoned when a new
/// request starts).
class peer_delay_initiator
{
public:
    enum class status : uint8_t
    {
        pending,  ///< Accepted; measurement not complete yet.
        complete, ///< A measurement is available from take().
        ignored,  ///< Did not match the outstanding request.
        multiple_responders, ///< A second response to the same request (linuxptp treats repeats as a fault).
    };

    explicit peer_delay_initiator(port_identity own) noexcept
        : m_own(own)
    {
    }

    /// @brief Start a new request; returns its sequenceId. Abandons any previous request.
    [[nodiscard]] uint16_t begin_request() noexcept;
    /// @brief Transmit instant of the request (t1).
    [[nodiscard]] status on_request_sent(uint16_t sequence_id, const local_timestamp& t1) noexcept;
    /// @brief Forget the outstanding request (send failure, link change).
    void abandon() noexcept;

    [[nodiscard]] status on_response(const message& resp, const local_timestamp& t4) noexcept;
    [[nodiscard]] status on_response_follow_up(const message& fup) noexcept;

    /// @brief Compute the link delay once complete. Consumes the measurement.
    [[nodiscard]] result<path_delay> take(uint32_t frequency_tolerance_ppb) noexcept;

    [[nodiscard]] bool outstanding() const noexcept
    {
        return m_active;
    }
    [[nodiscard]] const port_identity& responder() const noexcept
    {
        return m_responder;
    }

private:
    [[nodiscard]] status evaluate() noexcept;

    port_identity m_own;
    port_identity m_responder{};
    port_identity m_responder_fup{};
    uint16_t m_next_seq{0};
    uint16_t m_seq{0};
    bool m_active{false};
    bool m_t1_valid{false};
    bool m_resp_valid{false};
    bool m_fup_valid{false};
    bool m_one_step{false};
    bool m_complete{false};
    local_timestamp m_t1{};
    local_timestamp m_t4{};
    nanoseconds m_t2{0};
    nanoseconds m_t3{0};
    time_interval m_c_resp{};
    time_interval m_c_fup{};
};

} // namespace chronos::ptp
