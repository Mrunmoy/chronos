// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy

// Interoperability against chrony (chronyd) and ntpsec (ntpd) on loopback. Never manages the
// system clock: chronyd runs with -x (or -Q, query only), ntpd with "disable ntp".
// Each test is skipped when its daemon is absent or cannot bind.

#include "chronos/ntp/ntp_client.hpp"
#include "chronos/ntp/server.hpp"
#include "chronos/ntp/sntp_client.hpp"

#include "posix_udp.hpp"

#include <gtest/gtest.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include <ifaddrs.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>

extern char** environ;

namespace chronos::ntp
{
namespace
{

using interop::posix_udp_transport;
using interop::system_clock_reader;

constexpr const char* k_chronyd = "/opt/chrony/usr/sbin/chronyd";
constexpr const char* k_ntpd = "/usr/sbin/ntpd";

bool executable(const char* p)
{
    return ::access(p, X_OK) == 0;
}

bool has_interface_address(const char* addr)
{
    in_addr want{};
    ::inet_pton(AF_INET, addr, &want);
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0)
    {
        return false;
    }
    bool found = false;
    for (ifaddrs* i = list; i != nullptr; i = i->ifa_next)
    {
        if (i->ifa_addr != nullptr && i->ifa_addr->sa_family == AF_INET &&
            reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr == want.s_addr)
        {
            found = true;
        }
    }
    ::freeifaddrs(list);
    return found;
}

std::string temp_dir()
{
    char tmpl[] = "/tmp/chronos-interop-XXXXXX";
    const char* d = ::mkdtemp(tmpl);
    return d != nullptr ? std::string{d} : std::string{};
}

void write_file(const std::string& path, const std::string& text)
{
    std::ofstream f(path);
    f << text;
}

std::string read_file(const std::string& path)
{
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

/// @brief A child process with stdout/stderr redirected to @p log.
class child
{
public:
    child(std::vector<std::string> argv, const std::string& log)
    {
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, 1, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
        std::vector<char*> args;
        for (std::string& a : argv)
        {
            args.push_back(a.data());
        }
        args.push_back(nullptr);
        if (posix_spawn(&m_pid, args[0], &fa, nullptr, args.data(), environ) != 0)
        {
            m_pid = -1;
        }
        posix_spawn_file_actions_destroy(&fa);
    }
    ~child()
    {
        stop();
    }
    child(const child&) = delete;
    child& operator=(const child&) = delete;

    [[nodiscard]] bool running()
    {
        if (m_pid <= 0)
        {
            return false;
        }
        int st = 0;
        if (::waitpid(m_pid, &st, WNOHANG) == m_pid)
        {
            m_pid = -1;
            return false;
        }
        return true;
    }
    void stop()
    {
        if (m_pid > 0)
        {
            ::kill(m_pid, SIGTERM);
            int st = 0;
            ::waitpid(m_pid, &st, 0);
            m_pid = -1;
        }
    }

private:
    pid_t m_pid{-1};
};

void pump_for(posix_udp_transport& t, client_core* c, nanoseconds total)
{
    const nanoseconds end = interop::read_clock(CLOCK_MONOTONIC) + total;
    while (interop::read_clock(CLOCK_MONOTONIC) < end)
    {
        if (c != nullptr && c->service() == monotonic_time::max())
        {
            t.pump(milliseconds{100});
        }
        else
        {
            t.pump(milliseconds{20});
        }
    }
}

class collecting_sink final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& o) noexcept override
    {
        obs.push_back(o);
    }
    void on_reference_status(sync::reference_id, sync::reference_status) noexcept override
    {
    }
    std::vector<sync::time_observation> obs;
};

class os_random final : public random_source
{
public:
    [[nodiscard]] errc fill(std::span<uint8_t> out) noexcept override
    {
        std::FILE* f = std::fopen("/dev/urandom", "rb");
        if (f == nullptr)
        {
            return errc::unavailable;
        }
        const size_t n = std::fread(out.data(), 1, out.size(), f);
        std::fclose(f);
        return n == out.size() ? errc::ok : errc::unavailable;
    }
};

/// Offset of the observation against the host realtime clock (same clock on both ends).
int64_t offset_ns(const system_clock_reader& clock, const sync::time_observation& o)
{
    return (o.reference - clock.to_realtime(o.local)).count();
}

void report(const char* what, const system_clock_reader& clock,
            const std::vector<sync::time_observation>& obs)
{
    for (const auto& o : obs)
    {
        std::printf("[interop] %s: offset %lld ns delay %lld ns uncertainty %lld ns stratum %u\n",
                    what, static_cast<long long>(offset_ns(clock, o)),
                    static_cast<long long>(o.delay.count()),
                    static_cast<long long>(o.uncertainty.count()), o.stratum);
    }
}

// ── Chronos client -> chronyd server ────────────────────────────

TEST(ntp_interop, chronos_sntp_client_against_chronyd)
{
    if (!executable(k_chronyd))
    {
        GTEST_SKIP() << "chronyd not installed";
    }
    const std::string dir = temp_dir();
    const uint16_t port = 11123;
    write_file(dir + "/chrony.conf",
               "port " + std::to_string(port) + "\nbindaddress 127.0.0.1\nallow 127.0.0.1\n" +
                   "local stratum 8\ncmdport 0\npidfile " + dir + "/chronyd.pid\n" +
                   "driftfile " + dir + "/drift\n");
    child d({k_chronyd, "-d", "-x", "-f", dir + "/chrony.conf"}, dir + "/chronyd.log");
    ::usleep(500'000);
    if (!d.running())
    {
        GTEST_SKIP() << "chronyd did not start: " << read_file(dir + "/chronyd.log");
    }

    system_clock_reader clock;
    os_random rng;
    collecting_sink sink;
    posix_udp_transport t;
    ASSERT_TRUE(t.open("127.0.0.1", 0));
    sntp_client c{clock, rng, sink};
    server_config cfg;
    cfg.address = sync::endpoint::ipv4(127, 0, 0, 1, port);
    cfg.min_poll = 4;
    cfg.initial_burst = true;
    ASSERT_EQ(c.configure(cfg), errc::ok);
    ASSERT_EQ(c.attach(t), errc::ok);
    pump_for(t, &c, seconds{9});
    c.detach();
    report("chronos sntp -> chronyd", clock, sink.obs);
    ASSERT_GE(sink.obs.size(), 3U) << read_file(dir + "/chronyd.log");
    for (const auto& o : sink.obs)
    {
        EXPECT_EQ(o.stratum, 8);
        EXPECT_LT(std::llabs(offset_ns(clock, o)), 5'000'000);
        EXPECT_LT(o.delay, milliseconds{50});
    }
}

TEST(ntp_interop, chronos_ntp_client_against_chronyd)
{
    if (!executable(k_chronyd))
    {
        GTEST_SKIP() << "chronyd not installed";
    }
    const std::string dir = temp_dir();
    const uint16_t port = 11125;
    write_file(dir + "/chrony.conf",
               "port " + std::to_string(port) + "\nbindaddress 127.0.0.1\nallow 127.0.0.1\n" +
                   "local stratum 8\ncmdport 0\npidfile " + dir + "/chronyd.pid\n");
    child d({k_chronyd, "-d", "-x", "-f", dir + "/chrony.conf"}, dir + "/chronyd.log");
    ::usleep(500'000);
    if (!d.running())
    {
        GTEST_SKIP() << "chronyd did not start";
    }
    system_clock_reader clock;
    os_random rng;
    collecting_sink sink;
    posix_udp_transport t;
    ASSERT_TRUE(t.open("127.0.0.1", 0));
    ntp_client<1> c{clock, rng, sink};
    std::array<server_config, 1> cfg{};
    cfg[0].address = sync::endpoint::ipv4(127, 0, 0, 1, port);
    cfg[0].min_poll = 4;
    cfg[0].initial_burst = true;
    ASSERT_EQ(c.configure(cfg), errc::ok);
    ASSERT_EQ(c.attach(t), errc::ok);
    pump_for(t, &c, seconds{15});
    c.detach();
    report("chronos ntp -> chronyd", clock, sink.obs);
    ASSERT_FALSE(sink.obs.empty());
    EXPECT_LT(std::llabs(offset_ns(clock, sink.obs.back())), 5'000'000);
}

// ── Chronos client -> ntpd server ───────────────────────────────

TEST(ntp_interop, chronos_sntp_client_against_ntpd)
{
    if (!executable(k_ntpd))
    {
        GTEST_SKIP() << "ntpd not installed";
    }
    const std::string dir = temp_dir();
    // ntpd always serves on port 123. "disable ntp": never discipline the system clock.
    write_file(dir + "/ntp.conf", "interface ignore wildcard\ninterface listen 127.0.0.1\n"
                                  "disable ntp\ndisable monitor\n"
                                  "restrict default\n");
    child d({k_ntpd, "-n", "-c", dir + "/ntp.conf", "-p", dir + "/ntpd.pid"},
            dir + "/ntpd.log");
    ::usleep(1'500'000);
    if (!d.running())
    {
        GTEST_SKIP() << "ntpd did not start: " << read_file(dir + "/ntpd.log");
    }
    system_clock_reader clock;
    os_random rng;
    collecting_sink sink;
    posix_udp_transport t;
    ASSERT_TRUE(t.open("127.0.0.1", 0));
    sntp_client c{clock, rng, sink};
    server_config cfg;
    cfg.address = sync::endpoint::ipv4(127, 0, 0, 1, k_port);
    cfg.min_poll = 4;
    cfg.initial_burst = true;
    ASSERT_EQ(c.configure(cfg), errc::ok);
    ASSERT_EQ(c.attach(t), errc::ok);
    pump_for(t, &c, seconds{5});
    c.detach();
    // An ntpd without a reference answers LI=3 / stratum 16; Chronos must refuse those samples.
    std::printf("[interop] chronos sntp -> ntpd (unsynchronised): responses %u accepted %u "
                "unsynchronised %u\n",
                c.association().stats().responses, c.association().stats().accepted,
                c.association().stats().unsynchronised);
    EXPECT_GE(c.association().stats().responses, 2U) << read_file(dir + "/ntpd.log");
    EXPECT_EQ(c.association().stats().accepted, 0U);
    EXPECT_TRUE(sink.obs.empty());
}

// ── chronyd / ntpd clients -> Chronos server ────────────────────

class chronos_server_fixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        clock.q.state = sync_state::synchronised;
        clock.q.leap = leap_indicator::none;
        clock.q.max_error = microseconds{100};
        server_info info;
        info.stratum = 1;
        info.reference_id = ascii_id("TEST");
        info.reference_time = clock.realtime_now();
        server.set_info(info);
        server_options o;
        o.rate.enabled = false;
        server.set_options(o);
    }

    system_clock_reader clock;
    ntp_server<16> server{clock};
    posix_udp_transport t;
};

TEST_F(chronos_server_fixture, chronyd_query_against_chronos_server)
{
    if (!executable(k_chronyd))
    {
        GTEST_SKIP() << "chronyd not installed";
    }
    const uint16_t port = 11124;
    ASSERT_TRUE(t.open("127.0.0.1", port));
    ASSERT_EQ(server.attach(t), errc::ok);
    const std::string dir = temp_dir();
    write_file(dir + "/chrony.conf", "server 127.0.0.1 port " + std::to_string(port) +
                                         " iburst minpoll 0 maxpoll 0 maxsamples 6\n"
                                         "cmdport 0\nport 0\npidfile " +
                                         dir + "/chronyd.pid\n");
    // -Q: measure and print the offset, never touch the clock.
    child d({k_chronyd, "-Q", "-f", dir + "/chrony.conf"}, dir + "/chronyd.log");
    const nanoseconds end = interop::read_clock(CLOCK_MONOTONIC) + seconds{30};
    while (d.running() && interop::read_clock(CLOCK_MONOTONIC) < end)
    {
        t.pump(milliseconds{50});
    }
    const std::string log = read_file(dir + "/chronyd.log");
    std::printf("[interop] chronyd -Q -> chronos server: %s", log.c_str());
    std::printf("[interop] chronos server answered %u requests\n",
                server.engine().stats().answered);
    EXPECT_GE(server.engine().stats().answered, 1U);
    std::smatch m;
    ASSERT_TRUE(std::regex_search(log, m, std::regex(R"(wrong by (-?[0-9.]+) seconds)"))) << log;
    EXPECT_LT(std::abs(std::stod(m[1].str())), 0.005);
}

TEST_F(chronos_server_fixture, ntpd_client_against_chronos_server)
{
    if (!executable(k_ntpd))
    {
        GTEST_SKIP() << "ntpd not installed";
    }
    // ntpd uses port 123 at both ends and refuses loopback (127/8) servers, so the two need
    // distinct non-loopback local addresses: Chronos serves on 10.200.0.2:123 and ntpd uses
    // 10.200.0.1. CMake runs this test in a private network namespace (unshare -n) that adds
    // both to its own lo, so the host's network configuration is never touched.
    if (!has_interface_address("10.200.0.1") || !has_interface_address("10.200.0.2"))
    {
        GTEST_SKIP() << "10.200.0.1/2 not configured (run via the *_netns ctest entry)";
    }
    if (!t.open("10.200.0.2", k_port))
    {
        GTEST_SKIP() << "cannot bind 10.200.0.2:123";
    }
    ASSERT_EQ(server.attach(t), errc::ok);
    const std::string dir = temp_dir();
    write_file(dir + "/ntp.conf",
               "interface ignore wildcard\ninterface listen 10.200.0.1\n"
               "interface ignore 10.200.0.2\ndisable ntp\n"
               "server 10.200.0.2 iburst minpoll 4 maxpoll 4\n"
               "statsdir " + dir + "/\nstatistics peerstats\n"
               "filegen peerstats file peerstats type none enable\n");
    child d({k_ntpd, "-n", "-c", dir + "/ntp.conf", "-p", dir + "/ntpd.pid"},
            dir + "/ntpd.log");
    const nanoseconds end = interop::read_clock(CLOCK_MONOTONIC) + seconds{14};
    while (d.running() && interop::read_clock(CLOCK_MONOTONIC) < end)
    {
        t.pump(milliseconds{50});
    }
    if (!d.running())
    {
        GTEST_SKIP() << "ntpd exited: " << read_file(dir + "/ntpd.log");
    }
    d.stop();
    const std::string stats = read_file(dir + "/peerstats");
    std::printf("[interop] ntpd -> chronos server, peerstats "
                "(MJD s addr status offset delay dispersion jitter):\n%s",
                stats.c_str());
    std::printf("[interop] chronos server answered %u requests\n",
                server.engine().stats().answered);
    EXPECT_GE(server.engine().stats().answered, 3U) << read_file(dir + "/ntpd.log");
    // peerstats: MJD seconds address status offset delay dispersion jitter (seconds).
    const std::regex line(R"(\d+ [0-9.]+ 10\.200\.0\.2 ([0-9a-f]{4}) (-?[0-9.]+) ([0-9.]+))");
    size_t samples = 0;
    for (std::sregex_iterator i(stats.begin(), stats.end(), line), e; i != e; ++i)
    {
        ++samples;
        EXPECT_LT(std::abs(std::stod((*i)[2].str())), 0.005);
        EXPECT_LT(std::stod((*i)[3].str()), 0.05);
    }
    EXPECT_GE(samples, 3U) << stats;
}

} // namespace
} // namespace chronos::ntp
