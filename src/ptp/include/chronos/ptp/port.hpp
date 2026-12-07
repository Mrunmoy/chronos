// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file port.hpp
/// @brief Single-port PTP ordinary clock: slave operation producing time observations, and
///        enough master/grandmaster operation for Chronos-to-Chronos and linuxptp tests.
///
/// ## Supported profile scope
/// Derived from linuxptp (git 227bbd4) behaviour and public documentation; NOT verified against
/// IEEE 1588 text and no conformance to IEEE 1588 or any profile is claimed.
/// * PTP version 2 messages (minor version 1 transmitted, any minor accepted), one domain,
///   multicast operation over any sync::datagram_transport (UDP/IPv4 319/320, raw Ethernet
///   0x88F7, ...); unicast negotiation is not implemented.
/// * Ordinary clock with one port; full or slave-only state machine (linuxptp ptp_fsm /
///   ptp_slave_fsm); BMCA as linuxptp bmc.c; foreign-master qualification as linuxptp
///   (first Announce not counted, qualified with 2 current Announces, current = received
///   within 4 of the sender's announce intervals).
/// * Slave: one-step and two-step Sync (Follow_Up before or after Sync), E2E delay
///   (Delay_Req/Delay_Resp) or P2P delay (Pdelay_Req/Resp/Resp_Follow_Up, initiator and
///   responder). Observations are reported, never applied: the servo belongs to discipline.
/// * Master: two-step Sync + Follow_Up, Announce, Delay_Resp. One-step transmission needs
///   hardware that rewrites packets on the fly and is not supported.
/// * Not implemented: boundary and transparent clocks, 802.1AS/gPTP (transportSpecific 1,
///   neighbour rate ratio, follow-up information TLV), unicast negotiation, management
///   responses, path trace, alternate timescale TLVs, authentication, delay asymmetry
///   correction, the PRE_MASTER qualification path of multi-port clocks.
///
/// ## Chronos decisions (no linuxptp counterpart, or deliberately different)
/// * UNCALIBRATED -> SLAVE after the first complete offset observation (linuxptp waits for its
///   servo to lock); discipline may report_synchronization_fault() to go back.
/// * Delay_Req is sent on the first Sync completed after the delay-request interval elapses,
///   so |t3 - t2| stays small; linuxptp uses a randomised timer.
/// * The announce receipt timeout is not randomised.
/// * Sequence ids: a Sync/Follow_Up/Announce up to 128 behind the last accepted one from the
///   same sender is dropped as duplicate or reordered; further back is a sender restart.
/// * Observation uncertainty = rx timestamp uncertainty + delay uncertainty + path asymmetry
///   bound (default: the mean path delay itself, the worst case).
/// * Timescale: with the PTP timescale flag the reference UTC is PTP time minus
///   currentUtcOffset (trust unauthenticated); without currentUtcOffsetValid the configured
///   fallback offset is used and trust is untrusted; an ARB timescale is reported as-is with
///   trust untrusted.
/// * stratum = 1 + stepsRemoved (max 15) when timeTraceable is set, else 15.
///
/// ## Timestamps
/// Event messages need packet timestamps. Software timestamps (local monotonic) are used
/// directly; hardware timestamps go through the configured @ref timestamp_correlator and gain
/// its uncertainty. Validation in this repository covers software timestamps and synthetic
/// hardware-domain timestamps only; real NIC/PHC timestamping is not validated here.
///
/// ## Execution context
/// Chronos owns no thread. on_receive/on_tx_complete/on_transport_state (from the transport)
/// and service() (from the integrator, by next_deadline()) must be serialised by the integrator;
/// none may run concurrently with another. Observations and status are delivered to the sink
/// from inside these calls. Transmit happens only from inside these calls.

#pragma once

#include "chronos/ptp/bmca.hpp"
#include "chronos/ptp/correlator.hpp"
#include "chronos/ptp/delay.hpp"
#include "chronos/ptp/message.hpp"
#include "chronos/ptp/types.hpp"

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/sync/observation.hpp"
#include "chronos/sync/transport.hpp"

#include <array>
#include <cstdint>

namespace chronos::ptp
{

struct port_config
{
    // ── data set ──
    clock_identity identity{};
    uint16_t port_number{1};
    uint8_t domain{0};
    uint8_t transport_specific{0};
    bool match_transport_specific{true}; ///< Ignore messages with another transportSpecific.
    uint8_t priority1{128};
    uint8_t priority2{128};
    clock_quality_fields quality{};      ///< Class forced to 255 when slave_only.
    bool slave_only{true};

    // ── intervals (log2 seconds; accepted range [-10, 22]) ──
    delay_mechanism delay{delay_mechanism::e2e};
    int8_t log_announce_interval{1};
    uint8_t announce_receipt_timeout{3};
    int8_t log_sync_interval{0};
    int8_t log_min_delay_req_interval{0};
    int8_t log_min_pdelay_req_interval{0};
    uint16_t max_steps_removed{255};     ///< linuxptp default.
    uint8_t clock_class_threshold{248};  ///< linuxptp default.

    // ── transport addressing ──
    sync::endpoint event_destination{};
    sync::endpoint general_destination{};
    sync::endpoint pdelay_event_destination{};
    sync::endpoint pdelay_general_destination{};

    // ── measurement ──
    uint32_t frequency_tolerance_ppb{100'000}; ///< Local vs remote rate bound (uncertainty).
    nanoseconds asymmetry_bound{-1};           ///< < 0: use the mean path delay.
    uint8_t delay_filter_length{1};            ///< Moving median length (1 = raw).
    const timestamp_correlator* correlator{nullptr}; ///< Required for hardware timestamps.
    /// Use clock_reader::monotonic_now() when the transport gives no packet timestamp.
    bool timestamp_fallback{false};
    nanoseconds fallback_uncertainty{1'000'000};
    nanoseconds delay_request_timeout{5'000'000'000}; ///< linuxptp delay_req_current.

    // ── observations ──
    sync::reference_id reference{0};
    int16_t fallback_utc_offset_s{37};          ///< linuxptp CURRENT_UTC_OFFSET.
    /// root_error when the grandmaster's clockAccuracy has no bound (0xFE unknown, ...). The
    /// default sync::k_unknown_error makes consumers with a finite error limit reject the
    /// observation; set a finite value only when the grandmaster's error is known out of band.
    nanoseconds unknown_accuracy_error{sync::k_unknown_error};

    // ── master ──
    uint8_t time_source{k_time_source_internal_oscillator};

    /// @brief UDP/IPv4 multicast destinations (224.0.1.129 and 224.0.0.107, ports 319/320).
    void use_udp_ipv4_multicast() noexcept;
    /// @brief Raw Ethernet multicast destinations (01-1B-19-00-00-00, 01-80-C2-00-00-0E).
    void use_ethernet_multicast() noexcept;
};

/// @brief Port counters (saturating at 2^32-1 is not needed: 32-bit wrap is acceptable for
///        diagnostics).
struct port_statistics
{
    std::array<uint32_t, 16> rx{};  ///< Accepted messages by type.
    std::array<uint32_t, 16> tx{};  ///< Messages accepted by the transport, by type.
    uint32_t malformed{0};
    uint32_t unsupported_version{0};
    uint32_t ignored{0};            ///< Own, wrong domain or transportSpecific.
    uint32_t not_from_parent{0};
    uint32_t wrong_state{0};
    uint32_t duplicate_or_stale{0};
    uint32_t sync_mismatch{0};
    uint32_t followup_mismatch{0};
    uint32_t missing_timestamp{0};
    uint32_t delay_resp_unmatched{0};
    uint32_t delay_rejected{0};
    uint32_t delay_timeouts{0};
    uint32_t pdelay_multiple_responses{0};
    uint32_t announce_rejected{0};  ///< stepsRemoved or clockClass limit.
    uint32_t foreign_table_full{0};
    uint32_t announce_timeouts{0};
    uint32_t send_failures{0};      ///< send() refused.
    uint32_t tx_failures{0};        ///< Completed with an error.
    uint32_t observations{0};
    uint32_t observation_errors{0}; ///< Arithmetic out of range.
};

/// @brief Last slave measurement (diagnostics and tests).
struct measurement
{
    bool valid{false};
    master_time_sample sample{}; ///< Master timescale ns at the Sync receive instant.
    path_delay delay{};
};

class ordinary_clock final : public sync::transport_observer
{
public:
    static constexpr size_t k_max_foreign_masters = 8;
    static constexpr size_t k_max_delay_requests = 4;
    static constexpr size_t k_max_pdelay_responses = 2;
    static constexpr int32_t k_sequence_window = 128;

    /// @param transport, clock, sink Must outlive this object (or stop() must be called first).
    ordinary_clock(const port_config& cfg, sync::datagram_transport& transport,
                   const core::clock_reader& clock, sync::observation_sink& sink) noexcept;
    ~ordinary_clock();

    ordinary_clock(const ordinary_clock&) = delete;
    ordinary_clock& operator=(const ordinary_clock&) = delete;
    ordinary_clock(ordinary_clock&&) = delete;
    ordinary_clock& operator=(ordinary_clock&&) = delete;

    // ── lifecycle ──

    /// @brief Validate the configuration, attach to the transport and initialise the port.
    /// @return errc::invalid_argument (bad configuration), errc::busy (transport has another
    ///         observer), errc::invalid_state (already started).
    [[nodiscard]] errc start() noexcept;
    /// @brief Detach from the transport (no callbacks after return) and disable the port.
    void stop() noexcept;

    /// @brief Run expired timers (announce receipt, delay request pruning, pdelay, master
    ///        Announce/Sync transmission). Call at or after next_deadline().
    void service() noexcept;
    /// @brief Earliest instant service() has work; monotonic_time::max() when none.
    [[nodiscard]] monotonic_time next_deadline() const noexcept;

    /// @brief Discipline reports that it lost lock or stepped: SLAVE -> UNCALIBRATED and the
    ///        delay measurement restarts (linuxptp EV_SYNCHRONIZATION_FAULT on servo jump).
    void report_synchronization_fault() noexcept;

    // ── state ──

    [[nodiscard]] port_state state() const noexcept
    {
        return m_state;
    }
    [[nodiscard]] port_identity identity() const noexcept
    {
        return port_identity{m_cfg.identity, m_cfg.port_number};
    }
    /// @return Sender of the selected master's Announce, errc::not_found when none.
    [[nodiscard]] result<port_identity> parent() const noexcept;
    [[nodiscard]] const port_statistics& statistics() const noexcept
    {
        return m_stats;
    }
    [[nodiscard]] const measurement& last_measurement() const noexcept
    {
        return m_last;
    }
    /// @return Current (filtered) path delay, errc::unavailable when none yet.
    [[nodiscard]] result<path_delay> current_path_delay() const noexcept;

    // ── sync::transport_observer ──

    void on_transport_state(sync::transport_state state) noexcept override;
    void on_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                    const sync::transport_timestamp& rx_time) noexcept override;
    void on_tx_complete(uint32_t token, errc status,
                        const sync::transport_timestamp& tx_time) noexcept override;

private:
    struct foreign_master
    {
        bool used{false};
        port_identity sender{};
        uint8_t count{0};                        ///< Current counted Announces (0..2).
        std::array<monotonic_time, 2> rx{};      ///< Newest first.
        std::array<int8_t, 2> log_interval{};
        bool has_content{false};
        header hdr{};
        announce_body announce{};
        uint16_t last_sequence{0};
        monotonic_time last_seen{};              ///< Newest Announce, counted or not.
        int8_t last_log_interval{0};
    };

    struct delay_request
    {
        bool used{false};
        bool t3_valid{false};
        uint16_t sequence_id{0};
        monotonic_time sent_at{};
        local_timestamp t3{};
        sync_sample sync{};
    };

    struct pdelay_response
    {
        bool used{false};
        uint16_t sequence_id{0};
        port_identity requester{};
        time_interval correction{};
        uint8_t domain{0};
        uint8_t transport_specific{0};
        monotonic_time sent_at{};
    };

    enum class syfu : uint8_t
    {
        empty,
        have_sync,
        have_follow_up,
    };

    enum class tx_kind : uint8_t
    {
        general = 0,
        sync = 1,
        delay_req = 2,
        pdelay_req = 3,
        pdelay_resp = 4,
    };

    // receive path
    [[nodiscard]] bool ignore(const message& m) const noexcept;
    [[nodiscard]] result<local_timestamp> to_local(const sync::transport_timestamp& ts) const noexcept;
    void process_announce(const message& m, monotonic_time now) noexcept;
    void process_sync(const message& m, const sync::transport_timestamp& rx) noexcept;
    void process_follow_up(const message& m) noexcept;
    void process_delay_req(const message& m, const sync::endpoint& from,
                           const sync::transport_timestamp& rx) noexcept;
    void process_delay_resp(const message& m) noexcept;
    void process_pdelay_req(const message& m, const sync::transport_timestamp& rx) noexcept;
    void process_pdelay_resp(const message& m, const sync::transport_timestamp& rx) noexcept;
    void process_pdelay_resp_follow_up(const message& m) noexcept;
    void synchronize(const sync_sample& s) noexcept;
    void finish_pdelay() noexcept;

    // foreign masters and BMCA
    [[nodiscard]] bool add_foreign(const message& m, monotonic_time now) noexcept;
    [[nodiscard]] bool update_current_master(const message& m, monotonic_time now) noexcept;
    [[nodiscard]] bool record_announce(foreign_master& fm, const message& m, monotonic_time now) noexcept;
    void prune(foreign_master& fm, monotonic_time now) const noexcept;
    [[nodiscard]] dataset to_dataset(const foreign_master& fm) const noexcept;
    [[nodiscard]] dataset local_dataset() const noexcept;
    [[nodiscard]] foreign_master* best() noexcept;
    void state_decision(monotonic_time now) noexcept;

    // state machine
    void dispatch(fsm_event e, bool master_changed) noexcept;
    void enter(port_state next) noexcept;
    void publish_status() noexcept;
    void flush_slave() noexcept;

    // transmit
    [[nodiscard]] header make_header(message_type t, uint16_t seq, int8_t log_interval) const noexcept;
    /// Failures are counted in statistics; the result lets callers release reserved slots.
    errc transmit(const message& m, const sync::endpoint& to, tx_kind kind,
                                bool event) noexcept;
    void send_delay_req(const sync_sample& s) noexcept;
    void send_pdelay_req() noexcept;
    void send_announce() noexcept;
    void send_sync() noexcept;
    [[nodiscard]] result<ptp_timestamp> to_ptp_time(const local_timestamp& t) const noexcept;
    [[nodiscard]] uint16_t time_flags() const noexcept;
    [[nodiscard]] int16_t utc_offset() const noexcept;

    // observations
    void report(const master_time_sample& s, const path_delay& d) noexcept;

    // timers
    [[nodiscard]] static nanoseconds interval(int8_t log2_seconds) noexcept;
    [[nodiscard]] monotonic_time now() const noexcept
    {
        return m_clock.monotonic_now();
    }

    port_config m_cfg;
    sync::datagram_transport& m_transport;
    const core::clock_reader& m_clock;
    sync::observation_sink& m_sink;

    bool m_attached{false};
    port_state m_state{port_state::initializing};
    sync::reference_status m_reported{sync::reference_status::inactive};
    bool m_status_published{false};
    port_statistics m_stats{};

    std::array<foreign_master, k_max_foreign_masters> m_foreign{};
    int m_best{-1};
    clock_identity m_best_id{};
    bool m_have_parent{false};
    port_identity m_parent{};
    header m_parent_hdr{};
    announce_body m_parent_announce{};

    syfu m_syfu{syfu::empty};
    uint16_t m_syfu_seq{0};
    local_timestamp m_pending_t2{};
    time_interval m_pending_correction{};
    nanoseconds m_pending_t1{0};
    bool m_have_sync_seq{false};
    uint16_t m_last_sync_seq{0};
    bool m_have_fup_seq{false};
    uint16_t m_last_fup_seq{0};

    std::array<delay_request, k_max_delay_requests> m_delay_reqs{};
    uint16_t m_delay_seq{0};
    delay_median_filter m_delay_filter;
    bool m_delay_valid{false};
    path_delay m_delay{};
    int8_t m_log_min_delay_req_interval{0};

    peer_delay_initiator m_pdelay;
    monotonic_time m_pdelay_sent_at{};
    delay_median_filter m_peer_filter;
    bool m_peer_valid{false};
    path_delay m_peer_delay{};
    std::array<pdelay_response, k_max_pdelay_responses> m_pdelay_resps{};

    measurement m_last{};

    bool m_announce_timer{false};
    monotonic_time m_announce_deadline{};
    bool m_delay_timer{false};
    monotonic_time m_delay_due{};
    bool m_pdelay_timer{false};
    monotonic_time m_pdelay_deadline{};
    bool m_announce_tx_timer{false};
    monotonic_time m_announce_tx_deadline{};
    bool m_sync_tx_timer{false};
    monotonic_time m_sync_tx_deadline{};
    uint16_t m_announce_tx_seq{0};
    uint16_t m_sync_tx_seq{0};

    std::array<uint8_t, 128> m_event_buffer{};
    std::array<uint8_t, 128> m_general_buffer{};
};

} // namespace chronos::ptp
