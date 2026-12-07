// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/bmca.hpp"

namespace chronos::ptp
{
namespace
{

[[nodiscard]] int order(const port_identity& a, const port_identity& b) noexcept
{
    const auto c = a <=> b;
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

// Returns a_better (+1) / b_better (-1) / 0 for a "smaller is better" field.
template <typename T>
[[nodiscard]] int lower_wins(T a, T b) noexcept
{
    return a < b ? 1 : (b < a ? -1 : 0);
}

} // namespace

comparison compare_topology(const dataset& a, const dataset& b) noexcept
{
    const uint32_t sa = a.steps_removed;
    const uint32_t sb = b.steps_removed;
    // More than one step apart: the shorter path wins outright.
    if (sa + 1U < sb)
    {
        return comparison::a_better;
    }
    if (sb + 1U < sa)
    {
        return comparison::b_better;
    }
    // One step apart: the shorter path wins, by quality when the longer one was received
    // from a port identity that sorts above the receiving port, by topology otherwise.
    if (sa < sb)
    {
        const int d = order(b.receiver, b.sender);
        return d < 0 ? comparison::a_better : (d > 0 ? comparison::a_better_by_topology : comparison::same);
    }
    if (sb < sa)
    {
        const int d = order(a.receiver, a.sender);
        return d < 0 ? comparison::b_better : (d > 0 ? comparison::b_better_by_topology : comparison::same);
    }
    // Equal steps: lower sender identity, then lower receiving port number.
    const int s = order(a.sender, b.sender);
    if (s != 0)
    {
        return s < 0 ? comparison::a_better_by_topology : comparison::b_better_by_topology;
    }
    const int r = lower_wins(a.receiver.port_number, b.receiver.port_number);
    if (r != 0)
    {
        return r > 0 ? comparison::a_better_by_topology : comparison::b_better_by_topology;
    }
    return comparison::same;
}

comparison compare(const dataset* a, const dataset* b) noexcept
{
    if (a == b)
    {
        return comparison::same;
    }
    if (b == nullptr)
    {
        return comparison::a_better;
    }
    if (a == nullptr)
    {
        return comparison::b_better;
    }
    if (a->identity == b->identity)
    {
        return compare_topology(*a, *b);
    }
    const int fields[] = {
        lower_wins(a->priority1, b->priority1),
        lower_wins(a->quality.clock_class, b->quality.clock_class),
        lower_wins(a->quality.clock_accuracy, b->quality.clock_accuracy),
        lower_wins(a->quality.offset_scaled_log_variance, b->quality.offset_scaled_log_variance),
        lower_wins(a->priority2, b->priority2),
    };
    for (const int f : fields)
    {
        if (f != 0)
        {
            return f > 0 ? comparison::a_better : comparison::b_better;
        }
    }
    // Identities differ here, so the tie-break always decides.
    return (a->identity < b->identity) ? comparison::a_better : comparison::b_better;
}

recommended_state state_decision(const dataset& local, const dataset* best, port_state current) noexcept
{
    if (best == nullptr && current == port_state::listening)
    {
        return recommended_state::listening;
    }
    if (local.quality.clock_class <= 127U)
    {
        return prefers_a(compare(&local, best)) ? recommended_state::grand_master
                                                 : recommended_state::passive;
    }
    if (prefers_a(compare(&local, best)))
    {
        return recommended_state::grand_master;
    }
    // Single port: the clock's best foreign master is necessarily on this port (S1).
    return recommended_state::slave;
}

port_state next_state(port_state s, fsm_event e, bool master_changed) noexcept
{
    if (e == fsm_event::initialize || e == fsm_event::powerup)
    {
        return port_state::initializing;
    }
    switch (s)
    {
    case port_state::initializing:
        if (e == fsm_event::fault_detected)
        {
            return port_state::faulty;
        }
        return e == fsm_event::init_complete ? port_state::listening : s;
    case port_state::faulty:
        if (e == fsm_event::designated_disabled)
        {
            return port_state::disabled;
        }
        return e == fsm_event::fault_cleared ? port_state::initializing : s;
    case port_state::disabled:
        return e == fsm_event::designated_enabled ? port_state::initializing : s;
    default: break;
    }

    // Events shared by every enabled state.
    if (e == fsm_event::designated_disabled)
    {
        return port_state::disabled;
    }
    if (e == fsm_event::fault_detected)
    {
        return port_state::faulty;
    }

    switch (s)
    {
    case port_state::listening:
        switch (e)
        {
        case fsm_event::announce_receipt_timeout: return port_state::master;
        case fsm_event::rs_master: return port_state::pre_master;
        case fsm_event::rs_grand_master: return port_state::grand_master;
        case fsm_event::rs_slave: return port_state::uncalibrated;
        case fsm_event::rs_passive: return port_state::passive;
        default: return s;
        }
    case port_state::pre_master:
        switch (e)
        {
        case fsm_event::qualification_timeout: return port_state::master;
        case fsm_event::rs_slave: return port_state::uncalibrated;
        case fsm_event::rs_passive: return port_state::passive;
        default: return s;
        }
    case port_state::master:
    case port_state::grand_master:
        switch (e)
        {
        case fsm_event::rs_slave: return port_state::uncalibrated;
        case fsm_event::rs_passive: return port_state::passive;
        default: return s;
        }
    case port_state::passive:
        switch (e)
        {
        case fsm_event::announce_receipt_timeout: return port_state::master;
        case fsm_event::rs_master: return port_state::pre_master;
        case fsm_event::rs_grand_master: return port_state::grand_master;
        case fsm_event::rs_slave: return port_state::uncalibrated;
        default: return s;
        }
    case port_state::uncalibrated:
        switch (e)
        {
        case fsm_event::announce_receipt_timeout: return port_state::master;
        case fsm_event::master_clock_selected: return port_state::slave;
        case fsm_event::rs_master: return port_state::pre_master;
        case fsm_event::rs_grand_master: return port_state::grand_master;
        case fsm_event::rs_slave: return port_state::uncalibrated;
        case fsm_event::rs_passive: return port_state::passive;
        default: return s;
        }
    case port_state::slave:
        switch (e)
        {
        case fsm_event::announce_receipt_timeout: return port_state::master;
        case fsm_event::synchronization_fault: return port_state::uncalibrated;
        case fsm_event::rs_master: return port_state::pre_master;
        case fsm_event::rs_grand_master: return port_state::grand_master;
        case fsm_event::rs_slave: return master_changed ? port_state::uncalibrated : s;
        case fsm_event::rs_passive: return port_state::passive;
        default: return s;
        }
    default: return s;
    }
}

port_state next_state_slave_only(port_state s, fsm_event e, bool master_changed) noexcept
{
    if (e == fsm_event::initialize || e == fsm_event::powerup)
    {
        return port_state::initializing;
    }
    switch (s)
    {
    case port_state::initializing:
    case port_state::faulty:
    case port_state::disabled: return next_state(s, e, master_changed);
    case port_state::listening:
    case port_state::uncalibrated:
    case port_state::slave: break;
    default: return s; // Master/passive states are unreachable for a slave-only port.
    }
    if (e == fsm_event::designated_disabled)
    {
        return port_state::disabled;
    }
    if (e == fsm_event::fault_detected)
    {
        return port_state::faulty;
    }
    const bool not_slave = e == fsm_event::announce_receipt_timeout || e == fsm_event::rs_master ||
                           e == fsm_event::rs_grand_master || e == fsm_event::rs_passive;
    switch (s)
    {
    case port_state::listening:
        if (e == fsm_event::rs_slave)
        {
            return port_state::uncalibrated;
        }
        return s;
    case port_state::uncalibrated:
        if (not_slave)
        {
            return port_state::listening;
        }
        return e == fsm_event::master_clock_selected ? port_state::slave : s;
    case port_state::slave:
        if (not_slave)
        {
            return port_state::listening;
        }
        if (e == fsm_event::synchronization_fault)
        {
            return port_state::uncalibrated;
        }
        if (e == fsm_event::rs_slave && master_changed)
        {
            return port_state::uncalibrated;
        }
        return s;
    default: return s;
    }
}

} // namespace chronos::ptp
