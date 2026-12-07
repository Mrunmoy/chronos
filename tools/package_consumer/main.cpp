// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

namespace
{

class fixed_counter final : public chronos::clocksource::clocksource
{
public:
    fixed_counter()
    {
        m_info.frequency_hz = 1'000'000;
        m_info.width_bits = 32;
    }
    [[nodiscard]] uint64_t read() const noexcept override
    {
        return m_value;
    }
    [[nodiscard]] const chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }
    uint64_t m_value{0};

private:
    chronos::clocksource::clocksource_info m_info{};
};

} // namespace

int main()
{
    fixed_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        return 1;
    }
    counter.m_value = 2'500'000;
    const auto ns = tk.monotonic_now().time_since_epoch().count();
    std::printf("monotonic_ns=%lld\n", static_cast<long long>(ns));
    return ns == 2'500'000'000 ? 0 : 2;
}
