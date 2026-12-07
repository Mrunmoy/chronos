// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/bmca.hpp"

#include <gtest/gtest.h>

namespace chronos::ptp
{
namespace
{

clock_identity cid(uint8_t v)
{
    return clock_identity{{v, v, v, v, v, v, v, v}};
}

dataset ds(uint8_t id)
{
    dataset d;
    d.priority1 = 128;
    d.identity = cid(id);
    d.quality = clock_quality_fields{248, 0xFE, 0xFFFF};
    d.priority2 = 128;
    d.steps_removed = 0;
    d.sender = port_identity{cid(id), 1};
    d.receiver = port_identity{cid(0x50), 1};
    return d;
}

TEST(ptp_bmca, field_precedence_follows_linuxptp_dscmp)
{
    // Each field decides only when every earlier field ties.
    dataset a = ds(9);
    dataset b = ds(1); // b wins the final identity tie-break
    EXPECT_EQ(compare(&a, &b), comparison::b_better);

    a.priority2 = 127; // priority2 beats identity
    EXPECT_EQ(compare(&a, &b), comparison::a_better);
    b.quality.offset_scaled_log_variance = 0x4000; // variance beats priority2
    EXPECT_EQ(compare(&a, &b), comparison::b_better);
    a.quality.clock_accuracy = 0x21; // accuracy beats variance
    EXPECT_EQ(compare(&a, &b), comparison::a_better);
    b.quality.clock_class = 6; // class beats accuracy
    EXPECT_EQ(compare(&a, &b), comparison::b_better);
    a.priority1 = 1; // priority1 beats class
    EXPECT_EQ(compare(&a, &b), comparison::a_better);
    EXPECT_EQ(compare(&b, &a), comparison::b_better);
}

TEST(ptp_bmca, null_and_self)
{
    const dataset a = ds(1);
    EXPECT_EQ(compare(&a, nullptr), comparison::a_better);
    EXPECT_EQ(compare(nullptr, &a), comparison::b_better);
    EXPECT_EQ(compare(&a, &a), comparison::same);
    EXPECT_EQ(compare(nullptr, nullptr), comparison::same);
}

TEST(ptp_bmca, topology_when_same_grandmaster)
{
    dataset a = ds(7);
    dataset b = ds(7);
    // Steps differ by more than one: fewer steps wins outright.
    a.steps_removed = 1;
    b.steps_removed = 3;
    EXPECT_EQ(compare(&a, &b), comparison::a_better);
    EXPECT_EQ(compare(&b, &a), comparison::b_better);
    // One step apart: depends on B's receiver vs sender ordering.
    b.steps_removed = 2;
    b.receiver = port_identity{cid(0x10), 1};
    b.sender = port_identity{cid(0x20), 1};
    EXPECT_EQ(compare(&a, &b), comparison::a_better); // receiver < sender
    b.receiver = port_identity{cid(0x30), 1};
    EXPECT_EQ(compare(&a, &b), comparison::a_better_by_topology);
    b.receiver = b.sender;
    EXPECT_EQ(compare(&a, &b), comparison::same); // linuxptp "error-1"
    // Equal steps: lower sender identity wins, then lower receiver port number.
    a = ds(7);
    b = ds(7);
    a.sender = port_identity{cid(0x01), 2};
    b.sender = port_identity{cid(0x01), 3};
    EXPECT_EQ(compare(&a, &b), comparison::a_better_by_topology);
    b.sender = a.sender;
    a.receiver.port_number = 5;
    b.receiver.port_number = 4;
    EXPECT_EQ(compare(&a, &b), comparison::b_better_by_topology);
    b.receiver.port_number = 5;
    EXPECT_EQ(compare(&a, &b), comparison::same); // "error-2"
    EXPECT_TRUE(prefers_a(comparison::a_better_by_topology));
    EXPECT_FALSE(prefers_a(comparison::same));
}

TEST(ptp_bmca, state_decision_for_ordinary_clock)
{
    dataset local = ds(0x40);
    local.sender = port_identity{cid(0x40), 0};
    local.receiver = local.sender;
    dataset foreign = ds(0x20);

    EXPECT_EQ(state_decision(local, nullptr, port_state::listening), recommended_state::listening);
    EXPECT_EQ(state_decision(local, nullptr, port_state::slave), recommended_state::grand_master);
    EXPECT_EQ(state_decision(local, &foreign, port_state::listening), recommended_state::slave);
    local.priority1 = 10;
    EXPECT_EQ(state_decision(local, &foreign, port_state::listening), recommended_state::grand_master);
    // Class <= 127 clocks never become slaves (M1/P1).
    local.priority1 = 128;
    local.quality.clock_class = 6;
    foreign.quality.clock_class = 6;
    foreign.priority1 = 1;
    EXPECT_EQ(state_decision(local, &foreign, port_state::listening), recommended_state::passive);
    foreign.priority1 = 200;
    EXPECT_EQ(state_decision(local, &foreign, port_state::listening), recommended_state::grand_master);
    // Slave-only class 255 always loses to any foreign master.
    local.quality.clock_class = 255;
    local.priority1 = 0;
    foreign.priority1 = 255;
    foreign.quality.clock_class = 248;
    EXPECT_EQ(state_decision(local, &foreign, port_state::listening), recommended_state::grand_master);
    // (priority1 still dominates class, exactly as linuxptp dscmp; slave_only ports therefore
    // also use the slave-only state machine, which never enters a master state.)
}

TEST(ptp_fsm, full_state_machine_transitions)
{
    using s = port_state;
    using e = fsm_event;
    EXPECT_EQ(next_state(s::slave, e::initialize, false), s::initializing);
    EXPECT_EQ(next_state(s::initializing, e::init_complete, false), s::listening);
    EXPECT_EQ(next_state(s::initializing, e::fault_detected, false), s::faulty);
    EXPECT_EQ(next_state(s::faulty, e::fault_cleared, false), s::initializing);
    EXPECT_EQ(next_state(s::faulty, e::designated_disabled, false), s::disabled);
    EXPECT_EQ(next_state(s::disabled, e::designated_enabled, false), s::initializing);
    EXPECT_EQ(next_state(s::listening, e::announce_receipt_timeout, false), s::master);
    EXPECT_EQ(next_state(s::listening, e::rs_slave, false), s::uncalibrated);
    EXPECT_EQ(next_state(s::listening, e::rs_grand_master, false), s::grand_master);
    EXPECT_EQ(next_state(s::listening, e::rs_master, false), s::pre_master);
    EXPECT_EQ(next_state(s::listening, e::rs_passive, false), s::passive);
    EXPECT_EQ(next_state(s::pre_master, e::qualification_timeout, false), s::master);
    EXPECT_EQ(next_state(s::master, e::rs_slave, false), s::uncalibrated);
    EXPECT_EQ(next_state(s::master, e::announce_receipt_timeout, false), s::master);
    EXPECT_EQ(next_state(s::uncalibrated, e::master_clock_selected, false), s::slave);
    EXPECT_EQ(next_state(s::uncalibrated, e::announce_receipt_timeout, false), s::master);
    EXPECT_EQ(next_state(s::slave, e::synchronization_fault, false), s::uncalibrated);
    EXPECT_EQ(next_state(s::slave, e::rs_slave, false), s::slave);
    EXPECT_EQ(next_state(s::slave, e::rs_slave, true), s::uncalibrated);
    EXPECT_EQ(next_state(s::slave, e::announce_receipt_timeout, false), s::master);
    EXPECT_EQ(next_state(s::slave, e::fault_detected, false), s::faulty);
    EXPECT_EQ(next_state(s::passive, e::announce_receipt_timeout, false), s::master);
    EXPECT_EQ(next_state(s::grand_master, e::rs_passive, false), s::passive);
}

TEST(ptp_fsm, slave_only_state_machine_never_masters)
{
    using s = port_state;
    using e = fsm_event;
    for (const auto ev : {e::announce_receipt_timeout, e::rs_master, e::rs_grand_master, e::rs_passive})
    {
        EXPECT_EQ(next_state_slave_only(s::listening, ev, false), s::listening);
        EXPECT_EQ(next_state_slave_only(s::uncalibrated, ev, false), s::listening);
        EXPECT_EQ(next_state_slave_only(s::slave, ev, false), s::listening);
    }
    EXPECT_EQ(next_state_slave_only(s::listening, e::rs_slave, false), s::uncalibrated);
    EXPECT_EQ(next_state_slave_only(s::uncalibrated, e::master_clock_selected, false), s::slave);
    EXPECT_EQ(next_state_slave_only(s::slave, e::rs_slave, true), s::uncalibrated);
    EXPECT_EQ(next_state_slave_only(s::slave, e::rs_slave, false), s::slave);
    EXPECT_EQ(next_state_slave_only(s::slave, e::synchronization_fault, false), s::uncalibrated);
    EXPECT_EQ(next_state_slave_only(s::slave, e::designated_disabled, false), s::disabled);
    EXPECT_EQ(next_state_slave_only(s::initializing, e::init_complete, false), s::listening);
    EXPECT_EQ(next_state_slave_only(s::faulty, e::fault_cleared, false), s::initializing);
}

} // namespace
} // namespace chronos::ptp
