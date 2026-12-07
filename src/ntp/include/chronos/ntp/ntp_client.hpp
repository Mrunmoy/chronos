// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file ntp_client.hpp
/// @brief NTP client over several servers: per-association clock filter (RFC 5905 §10) and the
///        selection/cluster/combine system process (§11.2) producing one combined observation.
///
/// Per association: peer.hpp handles the on-wire protocol; every accepted sample goes through a
/// clock_filter. Whenever a filter publishes, the system process runs:
/// * fit(): LI != 3, stratum < 16, root distance <= MAXDIST + PHI * poll interval, not a loop
///   (refid equal to options.local_reference_id), reach != 0 (A.5.2 fit());
/// * root distance (A.5.5.2): max(MINDISP, rootdelay + delay) / 2 + rootdisp + aged peer
///   dispersion + jitter;
/// * select_combine() (selection.hpp);
/// * if the system peer's sample is newer than the last update (A.5.5.4 "never use an old
///   sample"), one sync::time_observation of kind ntp is emitted:
///     local       = time of the system peer's selected sample,
///     reference   = local + combined offset THETA,
///     uncertainty = system peer delay / 2 + aged dispersion + system jitter PSI,
///     root_error  = system peer root delay / 2 + root dispersion,
///     trust       = the weakest trust among survivors.
/// The clock discipline (§11.3) is not implemented: the observation is the output. A discipline
/// may feed its poll interval back through set_poll_target().

#pragma once

#include "chronos/ntp/client_core.hpp"
#include "chronos/ntp/clock_filter.hpp"
#include "chronos/ntp/selection.hpp"
#include "chronos/ntp/sntp_client.hpp"

#include <array>
#include <span>

namespace chronos::ntp
{

struct ntp_client_options : client_options
{
    sync::reference_id system_id{0}; ///< Source id of combined observations and system status.
    selection_params selection{};
    uint32_t local_reference_id{0};  ///< Our own refid when also serving (loop detection); 0 off.
};

/// @brief System variables (RFC 5905 Figure 25) as maintained by the client.
struct system_variables
{
    bool synchronised{false};     ///< The last system process found a majority.
    bool ever_synchronised{false};
    leap_indicator leap{leap_indicator::unknown};
    uint8_t stratum{k_max_stratum};
    size_t system_association{0};
    size_t survivors{0};
    nanoseconds offset{0};        ///< THETA, reference minus local monotonic.
    nanoseconds jitter{0};        ///< PSI.
    nanoseconds root_delay{0};
    nanoseconds root_dispersion{0};
    uint32_t reference_id{0};     ///< IPv4 address of the system peer (0 for other families).
    monotonic_time update_time{}; ///< s.t: local time of the last used sample.
    trust_level trust{trust_level::untrusted};
};

/// @brief Header variables retained from the last accepted packet of each association.
struct peer_variables
{
    leap_indicator leap{leap_indicator::unknown};
    uint8_t stratum{k_max_stratum};
    nanoseconds root_delay{0};
    nanoseconds root_dispersion{0};
    uint32_t reference_id{0};
    trust_level trust{trust_level::untrusted};
};

/// @brief The non-template system process shared by every ntp_client instantiation.
class system_process
{
public:
    struct inputs
    {
        std::span<peer> peers;
        std::span<clock_filter> filters;
        std::span<peer_variables> vars;
        std::span<candidate> candidates;
        std::span<interval_edge> edges;
    };

    void reset() noexcept
    {
        m_vars = system_variables{};
    }

    /// @brief Run selection/combine at @p now.
    /// @return true when @p out holds a new combined observation.
    bool update(const inputs& in, monotonic_time now, const ntp_client_options& options,
                sync::time_observation& out) noexcept;

    [[nodiscard]] const system_variables& variables() const noexcept
    {
        return m_vars;
    }

    /// @brief Root synchronisation distance of association @p i at @p now (A.5.5.2).
    [[nodiscard]] static nanoseconds root_distance(const clock_filter& f,
                                                   const peer_variables& v,
                                                   monotonic_time now) noexcept;

private:
    system_variables m_vars{};
};

/// @brief Shared sample handling of ntp_client (non-template part).
/// @return true when @p out holds a new combined observation.
bool ntp_process_sample(system_process& sys, const system_process::inputs& in, size_t index,
                        const peer_result& r, nanoseconds precision,
                        const ntp_client_options& options, monotonic_time now,
                        sync::time_observation& out) noexcept;

template <size_t MaxServers, size_t BufferSize = k_default_buffer_size>
class ntp_client final : public client_core
{
public:
    static_assert(MaxServers >= 1U && MaxServers <= client_core::k_max_peers_tracked,
                  "1..64 servers");
    static_assert(BufferSize >= k_header_size + k_max_mac_size, "buffer too small for a request");

    // ── construction ────────────────────────────────────────────

    /// @param clock, rng, sink Must outlive the client.
    ntp_client(const core::clock_reader& clock, random_source& rng,
               sync::observation_sink& sink) noexcept
        : client_core(clock, rng, sink, m_tx_storage, m_scratch_storage)
    {
    }

    ~ntp_client()
    {
        detach();
    }

    // ── configuration ───────────────────────────────────────────

    /// @brief Configure up to MaxServers servers. Only while detached.
    /// @return errc::invalid_state when attached, errc::no_resources when too many servers,
    ///         errc::invalid_argument when any server configuration is invalid (none is kept).
    [[nodiscard]] errc configure(std::span<const server_config> servers,
                                 const ntp_client_options& options = {}) noexcept
    {
        if (attached())
        {
            return errc::invalid_state;
        }
        if (servers.size() > MaxServers)
        {
            return errc::no_resources;
        }
        m_options = options;
        m_ntp_options = options;
        m_count = 0;
        for (size_t i = 0; i < servers.size(); ++i)
        {
            if (!ok(m_peers[i].configure(servers[i], environment(options))))
            {
                return errc::invalid_argument;
            }
        }
        m_count = servers.size();
        on_stopped();
        return errc::ok;
    }

    /// @brief Poll exponent requested by the discipline while servers are reachable.
    void set_poll_target(int8_t exponent) noexcept
    {
        for (size_t i = 0; i < m_count; ++i)
        {
            m_peers[i].set_poll_target(exponent);
        }
    }

    /// @brief Restart association @p index (e.g. after DENY was resolved). Only when attached.
    [[nodiscard]] errc restart(size_t index) noexcept
    {
        if (!attached() || index >= m_count)
        {
            return errc::invalid_argument;
        }
        m_peers[index].start(m_clock.monotonic_now());
        m_filters[index].reset();
        report_all();
        return errc::ok;
    }

    // ── observers ───────────────────────────────────────────────

    [[nodiscard]] size_t server_count() const noexcept
    {
        return m_count;
    }
    [[nodiscard]] const peer& association(size_t index) const noexcept
    {
        return m_peers[index];
    }
    [[nodiscard]] const clock_filter& filter(size_t index) const noexcept
    {
        return m_filters[index];
    }
    [[nodiscard]] const system_variables& system() const noexcept
    {
        return m_system.variables();
    }

protected:
    [[nodiscard]] size_t peer_count() const noexcept override
    {
        return m_count;
    }
    [[nodiscard]] peer& peer_at(size_t index) noexcept override
    {
        return m_peers[index];
    }
    void on_sample(size_t index, const peer_result& r) noexcept override
    {
        sync::time_observation obs;
        if (ntp_process_sample(m_system, inputs(), index, r, log2_to_ns(m_options.precision),
                               m_ntp_options, m_clock.monotonic_now(), obs))
        {
            m_sink.on_observation(obs);
        }
        report_system();
    }
    void on_polled(size_t index, monotonic_time now) noexcept override
    {
        const uint8_t reach = m_peers[index].reach();
        if (reach == 0U)
        {
            m_filters[index].reset(); // eight polls without reply: back to the initial state
        }
        else if ((reach & 0x7U) == 0U)
        {
            m_filters[index].add_dummy(now);
        }
    }
    void on_stopped() noexcept override
    {
        for (clock_filter& f : m_filters)
        {
            f.reset();
        }
        m_system.reset();
        m_vars.fill(peer_variables{});
        report_system();
    }

private:
    [[nodiscard]] system_process::inputs inputs() noexcept
    {
        return system_process::inputs{std::span<peer>{m_peers.data(), m_count},
                                      std::span<clock_filter>{m_filters.data(), m_count},
                                      std::span<peer_variables>{m_vars.data(), m_count},
                                      m_candidates, m_edges};
    }

    void report_system() noexcept
    {
        const sync::reference_status s = !attached() ? sync::reference_status::inactive
                                         : m_system.variables().synchronised
                                             ? sync::reference_status::reachable
                                             : sync::reference_status::unsynchronised;
        if (s != m_system_reported)
        {
            m_system_reported = s;
            m_sink.on_reference_status(m_ntp_options.system_id, s);
        }
    }

    std::array<uint8_t, BufferSize> m_tx_storage{};
    std::array<uint8_t, BufferSize> m_scratch_storage{};
    std::array<peer, MaxServers> m_peers{};
    std::array<clock_filter, MaxServers> m_filters{};
    std::array<peer_variables, MaxServers> m_vars{};
    std::array<candidate, MaxServers> m_candidates{};
    std::array<interval_edge, 3U * MaxServers> m_edges{};
    system_process m_system{};
    ntp_client_options m_ntp_options{};
    size_t m_count{0};
    sync::reference_status m_system_reported{sync::reference_status::inactive};
};

} // namespace chronos::ntp
