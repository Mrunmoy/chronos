// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/registry.hpp"

namespace chronos::compat
{

namespace
{

// Constant-initialised (no static constructor, no destructor registration), so time functions
// called from other static initialisers see an empty registry rather than an unconstructed one.
constinit registry_slot<const clock_provider> g_provider;
constinit registry_slot<clock_writer> g_writer;
constinit registry_slot<wait_environment> g_wait;

} // namespace

errc register_clock_provider(const clock_provider& provider) noexcept
{
    return g_provider.attach(provider);
}

errc unregister_clock_provider(const clock_provider& provider) noexcept
{
    return g_provider.detach(provider);
}

const clock_provider* registered_clock_provider() noexcept
{
    return g_provider.get();
}

errc register_clock_writer(clock_writer& writer) noexcept
{
    return g_writer.attach(writer);
}

errc unregister_clock_writer(const clock_writer& writer) noexcept
{
    return g_writer.detach(writer);
}

clock_writer* registered_clock_writer() noexcept
{
    return g_writer.get();
}

errc register_wait_environment(wait_environment& env) noexcept
{
    return g_wait.attach(env);
}

errc unregister_wait_environment(const wait_environment& env) noexcept
{
    return g_wait.detach(env);
}

wait_environment* registered_wait_environment() noexcept
{
    return g_wait.get();
}

} // namespace chronos::compat
