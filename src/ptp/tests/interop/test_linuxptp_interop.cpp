// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Interop with linuxptp ptp4l over a veth pair, software timestamps, UDP/IPv4 E2E.
// Needs root, ptp4l, and a prepared veth pair whose peer end lives in a network namespace
// (see src/ptp/tests/vectors/README.md); skipped otherwise. Real time passes (~15 s per test).
// Environment (defaults): CHRONOS_PTP_IF=vptpa CHRONOS_PTP_IF_ADDR=10.99.0.1
// CHRONOS_PTP_PEER_NETNS=ptpns CHRONOS_PTP_PEER_IF=vptpb CHRONOS_PTP4L=/usr/sbin/ptp4l

#include "chronos/ptp/port.hpp"
#include "posix_udp_transport.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <net/if.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <string>
#include <vector>

extern char** environ;

namespace chronos::ptp
{
namespace
{

std::string env(const char* name, const char* fallback)
{
    const char* v = std::getenv(name);
    return v != nullptr ? v : fallback;
}

class recorder final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& o) noexcept override
    {
        obs.push_back(o);
    }
    void on_reference_status(sync::reference_id, sync::reference_status) noexcept override {}
    std::vector<sync::time_observation> obs;
};

class ptp4l_process
{
public:
    ptp4l_process(const std::string& config_text, const std::string& tag)
    {
        const std::string dir = ::testing::TempDir();
        m_cfg = dir + "chronos_ptp4l_" + tag + ".cfg";
        m_log = dir + "chronos_ptp4l_" + tag + ".log";
        std::ofstream(m_cfg) << config_text;
        const std::string ns = env("CHRONOS_PTP_PEER_NETNS", "ptpns");
        const std::string ifn = env("CHRONOS_PTP_PEER_IF", "vptpb");
        const std::string bin = env("CHRONOS_PTP4L", "/usr/sbin/ptp4l");
        std::vector<std::string> args{"ip", "netns", "exec", ns, bin, "-i", ifn, "-f", m_cfg, "-m"};
        std::vector<char*> argv;
        for (auto& a : args)
        {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, 1, m_log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
        m_ok = posix_spawnp(&m_pid, "ip", &fa, nullptr, argv.data(), environ) == 0;
        posix_spawn_file_actions_destroy(&fa);
    }
    ~ptp4l_process()
    {
        if (m_ok)
        {
            ::kill(m_pid, SIGTERM);
            int st = 0;
            ::waitpid(m_pid, &st, 0);
        }
    }
    [[nodiscard]] bool ok() const
    {
        return m_ok;
    }
    [[nodiscard]] std::string log() const
    {
        std::ifstream f(m_log);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

private:
    std::string m_cfg;
    std::string m_log;
    pid_t m_pid{-1};
    bool m_ok{false};
};

bool environment_ready(std::string& why)
{
    if (::geteuid() != 0)
    {
        why = "needs root";
        return false;
    }
    if (::if_nametoindex(env("CHRONOS_PTP_IF", "vptpa").c_str()) == 0)
    {
        why = "interface missing (create the veth pair first)";
        return false;
    }
    if (::access(env("CHRONOS_PTP4L", "/usr/sbin/ptp4l").c_str(), X_OK) != 0)
    {
        why = "ptp4l not installed";
        return false;
    }
    return true;
}

port_config base_config()
{
    port_config c;
    c.identity = clock_identity{{0x02, 0xC4, 0x20, 0xFF, 0xFE, 0x00, 0x00, 0x01}};
    c.log_announce_interval = 0;
    c.log_sync_interval = 0;
    c.log_min_delay_req_interval = 0;
    c.use_udp_ipv4_multicast();
    return c;
}

void run_for(interop::posix_udp_transport& tp, ordinary_clock& port, const core::clock_reader& clk,
             int64_t seconds)
{
    const auto end = clk.monotonic_now() + nanoseconds{seconds * 1'000'000'000LL};
    while (clk.monotonic_now() < end)
    {
        tp.poll_once(10);
        port.service();
    }
}

TEST(ptp_interop, chronos_slave_follows_ptp4l_master)
{
    std::string why;
    if (!environment_ready(why))
    {
        GTEST_SKIP() << why;
    }
    interop::realtime_reader clk;
    interop::posix_udp_transport tp;
    const std::string err = tp.open(env("CHRONOS_PTP_IF", "vptpa").c_str(),
                                    env("CHRONOS_PTP_IF_ADDR", "10.99.0.1").c_str());
    ASSERT_TRUE(err.empty()) << err;
    ptp4l_process master("[global]\ntime_stamping software\nnetwork_transport UDPv4\n"
                         "delay_mechanism E2E\npriority1 100\nclockClass 6\nfree_running 1\n"
                         "logAnnounceInterval 0\nlogSyncInterval 0\nlogMinDelayReqInterval 0\n",
                         "master");
    ASSERT_TRUE(master.ok());

    recorder sink;
    port_config cfg = base_config();
    cfg.slave_only = true;
    ordinary_clock port(cfg, tp, clk, sink);
    ASSERT_EQ(port.start(), errc::ok);
    run_for(tp, port, clk, 15);
    port.stop();

    EXPECT_EQ(port.state(), port_state::disabled);
    ASSERT_GE(sink.obs.size(), 3U) << master.log();
    const auto& st = port.statistics();
    EXPECT_EQ(st.malformed, 0U);
    EXPECT_GT(st.rx[static_cast<size_t>(message_type::delay_resp)], 0U);
    for (const auto& o : sink.obs)
    {
        // ptp4l with software timestamping and free_running uses CLOCK_REALTIME and announces
        // an ARB timescale, so the reference equals the master's CLOCK_REALTIME: the same clock
        // the local reader uses.
        const int64_t diff =
            o.reference.time_since_epoch().count() - o.local.time_since_epoch().count();
        EXPECT_LT(std::llabs(diff), 1'000'000) << diff;
        EXPECT_GE(o.delay.count(), 0);
        EXPECT_LT(o.delay.count(), 1'000'000);
        EXPECT_LE(std::llabs(diff), o.uncertainty.count());
        EXPECT_EQ(o.trust, trust_level::untrusted);
    }
    const auto& last = sink.obs.back();
    std::printf(
        "observations=%zu last offset(ref-local)=%lld ns delay=%lld ns uncertainty=%lld ns\n",
        sink.obs.size(),
        static_cast<long long>(last.reference.time_since_epoch().count() -
                               last.local.time_since_epoch().count()),
        static_cast<long long>(last.delay.count()),
        static_cast<long long>(last.uncertainty.count()));
}

TEST(ptp_interop, ptp4l_slave_follows_chronos_master)
{
    std::string why;
    if (!environment_ready(why))
    {
        GTEST_SKIP() << why;
    }
    interop::realtime_reader clk;
    interop::posix_udp_transport tp;
    const std::string err = tp.open(env("CHRONOS_PTP_IF", "vptpa").c_str(),
                                    env("CHRONOS_PTP_IF_ADDR", "10.99.0.1").c_str());
    ASSERT_TRUE(err.empty()) << err;
    ptp4l_process slave("[global]\ntime_stamping software\nnetwork_transport UDPv4\n"
                        "delay_mechanism E2E\nslaveOnly 1\nfree_running 1\n"
                        "logMinDelayReqInterval 0\n",
                        "slave");
    ASSERT_TRUE(slave.ok());

    recorder sink;
    port_config cfg = base_config();
    cfg.slave_only = false;
    cfg.priority1 = 50;
    cfg.quality.clock_class = 248;
    ordinary_clock port(cfg, tp, clk, sink);
    ASSERT_EQ(port.start(), errc::ok);
    run_for(tp, port, clk, 15);
    const auto st = port.statistics();
    port.stop();

    const std::string log = slave.log();
    EXPECT_NE(log.find("02c420.fffe.000001"), std::string::npos) << log;
    EXPECT_NE(log.find("master offset"), std::string::npos) << log;
    EXPECT_GT(st.tx[static_cast<size_t>(message_type::delay_resp)], 0U);
    std::printf("ptp4l log tail:\n%s\n",
                log.substr(log.size() > 600 ? log.size() - 600 : 0).c_str());
}

} // namespace
} // namespace chronos::ptp
