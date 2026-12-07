// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/registry.hpp"

#include "fakes.hpp"

#include <gtest/gtest.h>

namespace chronos::compat
{
namespace
{

TEST(registry_slot, starts_empty_and_publishes_one_object)
{
    registry_slot<int> slot;
    int a = 1;
    int b = 2;
    EXPECT_EQ(slot.get(), nullptr);
    EXPECT_EQ(slot.attach(a), errc::ok);
    EXPECT_EQ(slot.get(), &a);
    EXPECT_EQ(slot.attach(b), errc::busy);
    EXPECT_EQ(slot.get(), &a);
}

TEST(registry_slot, detach_only_removes_the_registered_object)
{
    registry_slot<int> slot;
    int a = 1;
    int b = 2;
    ASSERT_EQ(slot.attach(a), errc::ok);
    EXPECT_EQ(slot.detach(b), errc::not_found);
    EXPECT_EQ(slot.get(), &a);
    EXPECT_EQ(slot.detach(a), errc::ok);
    EXPECT_EQ(slot.get(), nullptr);
    EXPECT_EQ(slot.detach(a), errc::not_found);
    EXPECT_EQ(slot.attach(b), errc::ok);
    EXPECT_EQ(slot.get(), &b);
}

TEST(registry, process_slots_are_independent_and_start_empty)
{
    EXPECT_EQ(registered_clock_provider(), nullptr);
    EXPECT_EQ(registered_clock_writer(), nullptr);
    EXPECT_EQ(registered_wait_environment(), nullptr);

    test::fake_provider p;
    test::fake_writer w;
    {
        test::registration_guard g(&p, &w, nullptr);
        EXPECT_EQ(registered_clock_provider(), &p);
        EXPECT_EQ(registered_clock_writer(), &w);
        EXPECT_EQ(registered_wait_environment(), nullptr);

        test::fake_provider other;
        EXPECT_EQ(register_clock_provider(other), errc::busy);
        EXPECT_EQ(unregister_clock_provider(other), errc::not_found);
        EXPECT_EQ(registered_clock_provider(), &p);
    }
    EXPECT_EQ(registered_clock_provider(), nullptr);
    EXPECT_EQ(registered_clock_writer(), nullptr);
}

TEST(registry, replacement_is_unregister_then_register)
{
    test::fake_provider first;
    test::fake_provider second;
    ASSERT_EQ(register_clock_provider(first), errc::ok);
    ASSERT_EQ(unregister_clock_provider(first), errc::ok);
    ASSERT_EQ(register_clock_provider(second), errc::ok);
    EXPECT_EQ(registered_clock_provider(), &second);
    ASSERT_EQ(unregister_clock_provider(second), errc::ok);
}

} // namespace
} // namespace chronos::compat
