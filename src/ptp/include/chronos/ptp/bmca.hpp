// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file bmca.hpp
/// @brief Best master clock data set comparison, state decision and port state machines.
///
/// Behaviour derived from linuxptp bmc.c (dscmp, dscmp2, bmc_state_decision) and fsm.c
/// (ptp_fsm, ptp_slave_fsm) at git 227bbd4715bf4cb735be4947e987032f41457585; not verified
/// against IEEE 1588 text. Like linuxptp, the "error-1"/"error-2" conditions of the topology
/// comparison return @ref comparison::same and are otherwise ignored.

#pragma once

#include "chronos/ptp/types.hpp"

#include <cstdint>

namespace chronos::ptp
{

/// @brief Data set used by the comparison ([LPTP] ds.h struct dataset, without the telecom
///        localPriority).
struct dataset
{
    uint8_t priority1{128};
    clock_identity identity{};
    clock_quality_fields quality{};
    uint8_t priority2{128};
    uint16_t steps_removed{0};
    port_identity sender{};   ///< Port the Announce came from (own identity, port 0, for D0).
    port_identity receiver{}; ///< Port that received it (own identity, port 0, for D0).
};

/// @brief Result of comparing data set A with B (values as linuxptp A_BETTER etc.).
enum class comparison : int8_t
{
    b_better_by_topology = -2,
    b_better = -1,
    same = 0,
    a_better = 1,
    a_better_by_topology = 2,
};

/// @brief A is preferred over B (either by quality or by topology).
[[nodiscard]] constexpr bool prefers_a(comparison c) noexcept
{
    return static_cast<int8_t>(c) > 0;
}

/// @brief Topology part of the comparison, used when both describe the same grandmaster.
[[nodiscard]] comparison compare_topology(const dataset& a, const dataset& b) noexcept;

/// @brief Full data set comparison. A null pointer is worse than any data set.
[[nodiscard]] comparison compare(const dataset* a, const dataset* b) noexcept;

/// @brief State recommended by the decision algorithm for the single port of an ordinary clock.
enum class recommended_state : uint8_t
{
    listening,    ///< Keep the current state (no foreign master while listening).
    grand_master, ///< M1/M2: the local clock is the best.
    passive,      ///< P1: class <= 127 clock that is not better than the foreign master.
    slave,        ///< S1: the best foreign master is on this port.
};

/// @brief bmc_state_decision specialised to an ordinary clock with one port, where the clock's
///        best foreign master and the port's best foreign master are the same record.
/// @param local      D0 (see @ref dataset).
/// @param best       Best qualified foreign master, or nullptr.
/// @param current    Current port state.
[[nodiscard]] recommended_state state_decision(const dataset& local, const dataset* best,
                                               port_state current) noexcept;

/// @brief Port state machine events ([LPTP] fsm.h).
enum class fsm_event : uint8_t
{
    none,
    powerup,
    initialize,
    designated_enabled,
    designated_disabled,
    fault_cleared,
    fault_detected,
    state_decision,
    qualification_timeout,
    announce_receipt_timeout,
    synchronization_fault,
    master_clock_selected,
    init_complete,
    rs_master,
    rs_grand_master,
    rs_slave,
    rs_passive,
};

/// @brief Full ordinary/boundary clock port state machine ([LPTP] ptp_fsm).
/// @param master_changed Non-zero when the selected master changed (mdiff).
[[nodiscard]] port_state next_state(port_state s, fsm_event e, bool master_changed) noexcept;

/// @brief Slave-only state machine ([LPTP] ptp_slave_fsm): never enters master states.
[[nodiscard]] port_state next_state_slave_only(port_state s, fsm_event e,
                                               bool master_changed) noexcept;

} // namespace chronos::ptp
