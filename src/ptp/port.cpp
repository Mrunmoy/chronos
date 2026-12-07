// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/port.hpp"

#include "chronos/core/arithmetic.hpp"

namespace chronos::ptp
{
namespace
{

constexpr uint8_t k_foreign_threshold = 2; // linuxptp FOREIGN_MASTER_THRESHOLD
constexpr int8_t k_min_log_interval = -10;  // linuxptp "bogus interval" bounds
constexpr int8_t k_max_log_interval = 22;

[[nodiscard]] bool log_interval_ok(int8_t v) noexcept
{
    return v >= k_min_log_interval && v <= k_max_log_interval;
}

[[nodiscard]] uint32_t make_token(uint8_t kind, uint16_t seq) noexcept
{
    return (uint32_t{kind} << 16) | seq;
}

[[nodiscard]] size_t type_index(message_type t) noexcept
{
    return static_cast<size_t>(t) & 0x0FU;
}

// Window during which a received Announce counts towards qualification: 4 of the sender's
// announce intervals (linuxptp msg_current).
[[nodiscard]] nanoseconds announce_window(int8_t log_interval) noexcept
{
    if (log_interval <= -31)
    {
        return nanoseconds{0};
    }
    if (log_interval >= 31)
    {
        return nanoseconds::max();
    }
    constexpr int64_t k_4s = 4'000'000'000;
    return log_interval < 0 ? nanoseconds{k_4s >> -log_interval} : nanoseconds{k_4s << log_interval};
}

[[nodiscard]] monotonic_time after(monotonic_time t, nanoseconds d) noexcept
{
    return monotonic_time{core::saturating_add(t.time_since_epoch(), d)};
}

[[nodiscard]] bool same_announce_data(const announce_body& a, const announce_body& b) noexcept
{
    // linuxptp announce_compare: priority1 .. stepsRemoved.
    return a.grandmaster_priority1 == b.grandmaster_priority1 &&
           a.grandmaster_quality == b.grandmaster_quality &&
           a.grandmaster_priority2 == b.grandmaster_priority2 &&
           a.grandmaster_identity == b.grandmaster_identity && a.steps_removed == b.steps_removed;
}

} // namespace

// ── port_config ─────────────────────────────────────────────────

void port_config::use_udp_ipv4_multicast() noexcept
{
    const auto& p = k_primary_ipv4;
    const auto& d = k_pdelay_ipv4;
    event_destination = sync::endpoint::ipv4(p[0], p[1], p[2], p[3], k_event_udp_port);
    general_destination = sync::endpoint::ipv4(p[0], p[1], p[2], p[3], k_general_udp_port);
    pdelay_event_destination = sync::endpoint::ipv4(d[0], d[1], d[2], d[3], k_event_udp_port);
    pdelay_general_destination = sync::endpoint::ipv4(d[0], d[1], d[2], d[3], k_general_udp_port);
}

void port_config::use_ethernet_multicast() noexcept
{
    sync::endpoint primary;
    primary.fam = sync::endpoint::family::ethernet;
    primary.port = k_ethertype;
    for (size_t i = 0; i < k_primary_mac.size(); ++i)
    {
        primary.address[i] = k_primary_mac[i];
    }
    sync::endpoint peer = primary;
    for (size_t i = 0; i < k_pdelay_mac.size(); ++i)
    {
        peer.address[i] = k_pdelay_mac[i];
    }
    event_destination = primary;
    general_destination = primary;
    pdelay_event_destination = peer;
    pdelay_general_destination = peer;
}

// ── construction and lifecycle ──────────────────────────────────

ordinary_clock::ordinary_clock(const port_config& cfg, sync::datagram_transport& transport,
                               const core::clock_reader& clock, sync::observation_sink& sink) noexcept
    : m_cfg(cfg)
    , m_transport(transport)
    , m_clock(clock)
    , m_sink(sink)
    , m_delay_filter(cfg.delay_filter_length)
    , m_log_min_delay_req_interval(cfg.log_min_delay_req_interval)
    , m_pdelay(port_identity{cfg.identity, cfg.port_number})
    , m_peer_filter(cfg.delay_filter_length)
{
    if (m_cfg.slave_only)
    {
        m_cfg.quality.clock_class = k_clock_class_slave_only;
    }
}

ordinary_clock::~ordinary_clock()
{
    stop();
}

errc ordinary_clock::start() noexcept
{
    if (m_attached)
    {
        return errc::invalid_state;
    }
    const bool intervals_ok = log_interval_ok(m_cfg.log_announce_interval) &&
                              log_interval_ok(m_cfg.log_sync_interval) &&
                              log_interval_ok(m_cfg.log_min_delay_req_interval) &&
                              log_interval_ok(m_cfg.log_min_pdelay_req_interval);
    if (!intervals_ok || m_cfg.announce_receipt_timeout == 0 || m_cfg.port_number == 0 ||
        m_cfg.port_number == 0xFFFFU || m_cfg.transport_specific > 0x0FU ||
        m_cfg.delay_request_timeout.count() <= 0 || m_cfg.fallback_uncertainty.count() < 0)
    {
        return errc::invalid_argument;
    }
    const errc a = m_transport.attach(*this);
    if (a != errc::ok)
    {
        return a;
    }
    m_attached = true;
    m_state = port_state::initializing;
    dispatch(fsm_event::initialize, false);
    if (m_transport.state() == sync::transport_state::available)
    {
        dispatch(fsm_event::init_complete, false);
    }
    else
    {
        dispatch(fsm_event::fault_detected, false);
    }
    return errc::ok;
}

void ordinary_clock::stop() noexcept
{
    if (!m_attached)
    {
        return;
    }
    m_transport.detach();
    m_attached = false;
    enter(port_state::disabled);
}

void ordinary_clock::report_synchronization_fault() noexcept
{
    m_delay_filter.reset();
    m_delay_valid = false;
    dispatch(fsm_event::synchronization_fault, false);
}

result<port_identity> ordinary_clock::parent() const noexcept
{
    if (!m_have_parent)
    {
        return errc::not_found;
    }
    return m_parent;
}

result<path_delay> ordinary_clock::current_path_delay() const noexcept
{
    if (m_cfg.delay == delay_mechanism::p2p)
    {
        return m_peer_valid ? result<path_delay>{m_peer_delay} : result<path_delay>{errc::unavailable};
    }
    return m_delay_valid ? result<path_delay>{m_delay} : result<path_delay>{errc::unavailable};
}

nanoseconds ordinary_clock::interval(int8_t log2_seconds) noexcept
{
    constexpr int64_t k_1s = 1'000'000'000;
    return log2_seconds < 0 ? nanoseconds{k_1s >> -log2_seconds} : nanoseconds{k_1s << log2_seconds};
}

// ── state machine ───────────────────────────────────────────────

void ordinary_clock::dispatch(fsm_event e, bool master_changed) noexcept
{
    const port_state next = m_cfg.slave_only ? next_state_slave_only(m_state, e, master_changed)
                                             : next_state(m_state, e, master_changed);
    if (next == m_state && e != fsm_event::initialize)
    {
        return;
    }
    enter(next);
}

void ordinary_clock::flush_slave() noexcept
{
    m_syfu = syfu::empty;
    for (auto& r : m_delay_reqs)
    {
        r.used = false;
    }
}

void ordinary_clock::enter(port_state next) noexcept
{
    m_state = next;
    m_announce_timer = false;
    m_delay_timer = false;
    m_announce_tx_timer = false;
    m_sync_tx_timer = false;
    const monotonic_time t = now();
    const nanoseconds announce_timeout{interval(m_cfg.log_announce_interval).count() *
                                       m_cfg.announce_receipt_timeout};
    const bool p2p = m_cfg.delay == delay_mechanism::p2p;

    switch (next)
    {
    case port_state::initializing: break;
    case port_state::faulty:
    case port_state::disabled:
        flush_slave();
        m_pdelay.abandon();
        m_pdelay_timer = false;
        m_peer_valid = false;
        m_peer_filter.reset();
        m_delay_valid = false;
        m_delay_filter.reset();
        for (auto& f : m_foreign)
        {
            f.used = false;
        }
        for (auto& r : m_pdelay_resps)
        {
            r.used = false;
        }
        m_best = -1;
        m_have_parent = false;
        break;
    case port_state::listening:
    case port_state::passive:
        m_announce_timer = true;
        m_announce_deadline = after(t, announce_timeout);
        break;
    case port_state::pre_master:
        // Unreachable for a one-port ordinary clock (state_decision never returns M3).
        break;
    case port_state::master:
    case port_state::grand_master:
        m_have_parent = false;
        m_announce_tx_timer = true;
        m_announce_tx_deadline = t;
        m_sync_tx_timer = true;
        m_sync_tx_deadline = after(t, interval(m_cfg.log_sync_interval));
        break;
    case port_state::uncalibrated:
        flush_slave();
        [[fallthrough]];
    case port_state::slave:
        m_announce_timer = true;
        m_announce_deadline = after(t, announce_timeout);
        if (!p2p)
        {
            m_delay_timer = true;
            if (next == port_state::uncalibrated)
            {
                m_delay_due = t;
            }
        }
        break;
    }
    if (p2p && next != port_state::initializing && next != port_state::faulty &&
        next != port_state::disabled && !m_pdelay_timer)
    {
        m_pdelay_timer = true;
        m_pdelay_deadline = t;
    }
    publish_status();
}

void ordinary_clock::publish_status() noexcept
{
    sync::reference_status s = sync::reference_status::inactive;
    switch (m_state)
    {
    case port_state::listening:
    case port_state::faulty: s = sync::reference_status::unreachable; break;
    case port_state::uncalibrated:
    case port_state::slave: s = sync::reference_status::reachable; break;
    default: s = sync::reference_status::inactive; break;
    }
    if (!m_status_published || s != m_reported)
    {
        m_status_published = true;
        m_reported = s;
        m_sink.on_reference_status(m_cfg.reference, s);
    }
}

void ordinary_clock::on_transport_state(sync::transport_state state) noexcept
{
    if (state == sync::transport_state::available)
    {
        if (m_state == port_state::faulty)
        {
            dispatch(fsm_event::fault_cleared, false);
            dispatch(fsm_event::init_complete, false);
        }
        return;
    }
    dispatch(fsm_event::fault_detected, false);
}

// ── BMCA and foreign masters ────────────────────────────────────

dataset ordinary_clock::local_dataset() const noexcept
{
    dataset d;
    d.priority1 = m_cfg.priority1;
    d.identity = m_cfg.identity;
    d.quality = m_cfg.quality;
    d.priority2 = m_cfg.priority2;
    d.steps_removed = 0;
    d.sender = port_identity{m_cfg.identity, 0};
    d.receiver = port_identity{m_cfg.identity, 0};
    return d;
}

dataset ordinary_clock::to_dataset(const foreign_master& fm) const noexcept
{
    dataset d;
    d.priority1 = fm.announce.grandmaster_priority1;
    d.identity = fm.announce.grandmaster_identity;
    d.quality = fm.announce.grandmaster_quality;
    d.priority2 = fm.announce.grandmaster_priority2;
    d.steps_removed = fm.announce.steps_removed;
    d.sender = fm.sender;
    d.receiver = identity();
    return d;
}

void ordinary_clock::prune(foreign_master& fm, monotonic_time t) const noexcept
{
    // Oldest last; drop entries that are no longer current.
    while (fm.count > 0)
    {
        const size_t i = fm.count - 1U;
        const monotonic_time expiry = after(fm.rx[i], announce_window(fm.log_interval[i]));
        if (t < expiry)
        {
            break;
        }
        --fm.count;
    }
}

bool ordinary_clock::record_announce(foreign_master& fm, const message& m, monotonic_time t) noexcept
{
    prune(fm, t);
    const bool broke_threshold = fm.count == k_foreign_threshold - 1U;
    const bool had_content = fm.has_content && fm.count > 0;
    const bool diff = had_content && !same_announce_data(fm.announce, m.announce);
    fm.rx[1] = fm.rx[0];
    fm.log_interval[1] = fm.log_interval[0];
    fm.rx[0] = t;
    fm.log_interval[0] = m.hdr.log_message_interval;
    if (fm.count < k_foreign_threshold)
    {
        ++fm.count;
    }
    fm.has_content = true;
    fm.hdr = m.hdr;
    fm.announce = m.announce;
    fm.last_sequence = m.hdr.sequence_id;
    fm.last_seen = t;
    fm.last_log_interval = m.hdr.log_message_interval;
    return broke_threshold || diff;
}

bool ordinary_clock::add_foreign(const message& m, monotonic_time t) noexcept
{
    for (auto& fm : m_foreign)
    {
        if (fm.used && fm.sender == m.hdr.source)
        {
            if (fm.has_content &&
                sequence::is_stale(fm.last_sequence, m.hdr.sequence_id, k_sequence_window))
            {
                ++m_stats.duplicate_or_stale;
                return false;
            }
            return record_announce(fm, m, t);
        }
    }
    // New sender: the first Announce creates the record but is not counted (linuxptp).
    foreign_master* slot = nullptr;
    for (size_t i = 0; i < m_foreign.size() && slot == nullptr; ++i)
    {
        if (!m_foreign[i].used)
        {
            slot = &m_foreign[i];
        }
    }
    for (size_t i = 0; i < m_foreign.size() && slot == nullptr; ++i)
    {
        foreign_master& fm = m_foreign[i];
        if (static_cast<int>(i) == m_best)
        {
            continue;
        }
        // Reuse only records that have heard nothing for a whole qualification window, so a
        // burst of new senders cannot evict a master that is still qualifying.
        prune(fm, t);
        if (fm.count == 0 && !(t < after(fm.last_seen, announce_window(fm.last_log_interval))))
        {
            slot = &fm;
        }
    }
    if (slot == nullptr)
    {
        ++m_stats.foreign_table_full;
        return false;
    }
    *slot = foreign_master{};
    slot->used = true;
    slot->sender = m.hdr.source;
    slot->has_content = true;
    slot->hdr = m.hdr;
    slot->announce = m.announce;
    slot->last_sequence = m.hdr.sequence_id;
    slot->last_seen = t;
    slot->last_log_interval = m.hdr.log_message_interval;
    return false;
}

bool ordinary_clock::update_current_master(const message& m, monotonic_time t) noexcept
{
    foreign_master* b = best();
    if (b == nullptr || b->sender != m.hdr.source)
    {
        return add_foreign(m, t);
    }
    if (sequence::is_stale(b->last_sequence, m.hdr.sequence_id, k_sequence_window))
    {
        ++m_stats.duplicate_or_stale;
        return false;
    }
    if (m_state != port_state::passive)
    {
        m_parent_hdr = m.hdr;
        m_parent_announce = m.announce;
    }
    m_announce_deadline = after(t, nanoseconds{interval(m_cfg.log_announce_interval).count() *
                                               m_cfg.announce_receipt_timeout});
    return record_announce(*b, m, t);
}

ordinary_clock::foreign_master* ordinary_clock::best() noexcept
{
    return m_best >= 0 ? &m_foreign[static_cast<size_t>(m_best)] : nullptr;
}

void ordinary_clock::state_decision(monotonic_time t) noexcept
{
    // port_compute_best: qualified records compete; losers at comparison time are cleared.
    int best_index = -1;
    dataset best_ds;
    for (size_t i = 0; i < m_foreign.size(); ++i)
    {
        foreign_master& fm = m_foreign[i];
        if (!fm.used || !fm.has_content)
        {
            continue;
        }
        prune(fm, t);
        if (fm.count < k_foreign_threshold)
        {
            continue;
        }
        const dataset ds = to_dataset(fm);
        if (best_index < 0 || prefers_a(compare(&ds, &best_ds)))
        {
            best_index = static_cast<int>(i);
            best_ds = ds;
        }
        else
        {
            fm.count = 0;
        }
    }

    const clock_identity best_id = best_index >= 0 ? best_ds.identity : m_cfg.identity;
    const port_identity best_sender = best_index >= 0 ? best_ds.sender : port_identity{};
    const bool fresh = best_id != m_best_id || best_index != m_best ||
                       (best_index >= 0 && (!m_have_parent || best_sender != m_parent));
    if (fresh)
    {
        m_delay_filter.reset();
        m_delay_valid = false;
        m_syfu = syfu::empty;
        m_have_sync_seq = false;
        m_have_fup_seq = false;
        m_last.valid = false;
    }
    m_best = best_index;
    m_best_id = best_id;

    const dataset local = local_dataset();
    const recommended_state rs = ptp::state_decision(local, best_index >= 0 ? &best_ds : nullptr, m_state);
    fsm_event e = fsm_event::none;
    switch (rs)
    {
    case recommended_state::listening: e = fsm_event::none; break;
    case recommended_state::grand_master: e = fsm_event::rs_grand_master; break;
    case recommended_state::passive: e = fsm_event::rs_passive; break;
    case recommended_state::slave:
    {
        const foreign_master& fm = m_foreign[static_cast<size_t>(best_index)];
        m_have_parent = true;
        m_parent = fm.sender;
        m_parent_hdr = fm.hdr;
        m_parent_announce = fm.announce;
        e = fsm_event::rs_slave;
        break;
    }
    }
    if (e != fsm_event::none)
    {
        dispatch(e, fresh);
    }
}

// ── receive path ────────────────────────────────────────────────

bool ordinary_clock::ignore(const message& m) const noexcept
{
    if (m_cfg.match_transport_specific && m.hdr.transport_specific != m_cfg.transport_specific)
    {
        return true;
    }
    if (m.hdr.source == identity() || m.hdr.domain != m_cfg.domain ||
        m.hdr.source.clock == m_cfg.identity)
    {
        return true;
    }
    return false;
}

result<local_timestamp> ordinary_clock::to_local(const sync::transport_timestamp& ts) const noexcept
{
    switch (ts.kind)
    {
    case sync::timestamp_kind::software:
        return local_timestamp{monotonic_time{ts.value}, ts.uncertainty};
    case sync::timestamp_kind::hardware:
    {
        if (m_cfg.correlator == nullptr)
        {
            return errc::unavailable;
        }
        const auto mapped = m_cfg.correlator->to_monotonic(ts.hw_clock, ts.value);
        if (!mapped)
        {
            return mapped.error();
        }
        return local_timestamp{mapped.value().time,
                               core::saturating_add(mapped.value().uncertainty, ts.uncertainty)};
    }
    case sync::timestamp_kind::none: break;
    }
    if (m_cfg.timestamp_fallback)
    {
        return local_timestamp{now(), m_cfg.fallback_uncertainty};
    }
    return errc::unavailable;
}

void ordinary_clock::on_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                                const sync::transport_timestamp& rx_time) noexcept
{
    if (m_state == port_state::initializing || m_state == port_state::faulty ||
        m_state == port_state::disabled)
    {
        return;
    }
    message m;
    const errc e = decode(payload, m);
    if (e == errc::not_supported)
    {
        ++m_stats.unsupported_version;
        return;
    }
    if (e != errc::ok)
    {
        ++m_stats.malformed;
        return;
    }
    if (ignore(m))
    {
        ++m_stats.ignored;
        return;
    }
    ++m_stats.rx[type_index(m.hdr.type)];
    switch (m.hdr.type)
    {
    case message_type::sync: process_sync(m, rx_time); break;
    case message_type::delay_req: process_delay_req(m, source, rx_time); break;
    case message_type::pdelay_req: process_pdelay_req(m, rx_time); break;
    case message_type::pdelay_resp: process_pdelay_resp(m, rx_time); break;
    case message_type::follow_up: process_follow_up(m); break;
    case message_type::delay_resp: process_delay_resp(m); break;
    case message_type::pdelay_resp_follow_up: process_pdelay_resp_follow_up(m); break;
    case message_type::announce: process_announce(m, now()); break;
    case message_type::signaling:
    case message_type::management:
        // Decoded and TLV-validated, otherwise ignored (no management/unicast support).
        break;
    }
}

void ordinary_clock::process_announce(const message& m, monotonic_time t) noexcept
{
    if (m.announce.steps_removed >= m_cfg.max_steps_removed ||
        m.announce.grandmaster_quality.clock_class > m_cfg.clock_class_threshold)
    {
        ++m_stats.announce_rejected;
        return;
    }
    bool changed = false;
    switch (m_state)
    {
    case port_state::listening:
    case port_state::pre_master:
    case port_state::master:
    case port_state::grand_master: changed = add_foreign(m, t); break;
    case port_state::passive:
    case port_state::uncalibrated:
    case port_state::slave: changed = update_current_master(m, t); break;
    default: return;
    }
    if (changed)
    {
        state_decision(t);
    }
}

void ordinary_clock::process_sync(const message& m, const sync::transport_timestamp& rx) noexcept
{
    if (m_state != port_state::uncalibrated && m_state != port_state::slave)
    {
        ++m_stats.wrong_state;
        return;
    }
    if (!m_have_parent || m.hdr.source != m_parent)
    {
        ++m_stats.not_from_parent;
        return;
    }
    if (m_have_sync_seq && sequence::is_stale(m_last_sync_seq, m.hdr.sequence_id, k_sequence_window))
    {
        ++m_stats.duplicate_or_stale;
        return;
    }
    const auto t2 = to_local(rx);
    if (!t2)
    {
        ++m_stats.missing_timestamp;
        return;
    }
    m_have_sync_seq = true;
    m_last_sync_seq = m.hdr.sequence_id;

    const auto origin = m.timestamp.to_ns();
    if (!m.hdr.has(flag::two_step))
    {
        m_syfu = syfu::empty;
        if (!origin)
        {
            ++m_stats.observation_errors;
            return;
        }
        synchronize(sync_sample{origin.value(), m.hdr.correction, t2.value(), m.hdr.sequence_id});
        return;
    }

    if (m_syfu == syfu::have_follow_up && m_syfu_seq == m.hdr.sequence_id)
    {
        int64_t c = 0;
        if (core::add_overflows(m.hdr.correction.scaled_ns, m_pending_correction.scaled_ns, c))
        {
            m_syfu = syfu::empty;
            ++m_stats.observation_errors;
            return;
        }
        m_syfu = syfu::empty;
        synchronize(sync_sample{m_pending_t1, time_interval{c}, t2.value(), m.hdr.sequence_id});
        return;
    }
    if (m_syfu != syfu::empty)
    {
        ++m_stats.sync_mismatch;
    }
    m_syfu = syfu::have_sync;
    m_syfu_seq = m.hdr.sequence_id;
    m_pending_t2 = t2.value();
    m_pending_correction = m.hdr.correction;
}

void ordinary_clock::process_follow_up(const message& m) noexcept
{
    if (m_state != port_state::uncalibrated && m_state != port_state::slave)
    {
        ++m_stats.wrong_state;
        return;
    }
    if (!m_have_parent || m.hdr.source != m_parent)
    {
        ++m_stats.not_from_parent;
        return;
    }
    if (m_have_fup_seq && sequence::is_stale(m_last_fup_seq, m.hdr.sequence_id, k_sequence_window))
    {
        ++m_stats.duplicate_or_stale;
        return;
    }
    m_have_fup_seq = true;
    m_last_fup_seq = m.hdr.sequence_id;
    const auto t1 = m.timestamp.to_ns();
    if (!t1)
    {
        ++m_stats.observation_errors;
        return;
    }
    if (m_syfu == syfu::have_sync && m_syfu_seq == m.hdr.sequence_id)
    {
        int64_t c = 0;
        m_syfu = syfu::empty;
        if (core::add_overflows(m_pending_correction.scaled_ns, m.hdr.correction.scaled_ns, c))
        {
            ++m_stats.observation_errors;
            return;
        }
        synchronize(sync_sample{t1.value(), time_interval{c}, m_pending_t2, m.hdr.sequence_id});
        return;
    }
    if (m_syfu != syfu::empty)
    {
        ++m_stats.followup_mismatch;
    }
    m_syfu = syfu::have_follow_up;
    m_syfu_seq = m.hdr.sequence_id;
    m_pending_t1 = t1.value();
    m_pending_correction = m.hdr.correction;
}

void ordinary_clock::synchronize(const sync_sample& s) noexcept
{
    if (s.correction.scaled_ns == time_interval::k_too_big)
    {
        ++m_stats.observation_errors;
        return;
    }
    const bool p2p = m_cfg.delay == delay_mechanism::p2p;
    if (!p2p && m_delay_timer && !(s.t2.time < m_delay_due))
    {
        send_delay_req(s);
    }
    const bool have_delay = p2p ? m_peer_valid : m_delay_valid;
    if (!have_delay)
    {
        return;
    }
    const path_delay d = p2p ? m_peer_delay : m_delay;
    const auto mt = master_time_at_receive(s, d, m_cfg.asymmetry_bound);
    if (!mt)
    {
        ++m_stats.observation_errors;
        return;
    }
    m_last.valid = true;
    m_last.sample = mt.value();
    m_last.delay = d;
    report(mt.value(), d);
    if (m_state == port_state::uncalibrated)
    {
        dispatch(fsm_event::master_clock_selected, false);
    }
}

void ordinary_clock::report(const master_time_sample& s, const path_delay& d) noexcept
{
    const uint16_t flags = m_parent_hdr.flags;
    const bool ptp_timescale = (flags & flag::ptp_timescale) != 0U;
    const bool utc_valid = (flags & flag::utc_offset_valid) != 0U;
    const int64_t offset_s = utc_valid ? m_parent_announce.current_utc_offset : m_cfg.fallback_utc_offset_s;

    sync::time_observation o;
    o.source = m_cfg.reference;
    o.kind = sync::reference_kind::ptp;
    o.local = s.local;
    o.uncertainty = s.uncertainty;
    o.delay = d.mean;
    int64_t ref = s.master.count();
    if (ptp_timescale)
    {
        if (core::sub_overflows(ref, offset_s * 1'000'000'000, ref))
        {
            ++m_stats.observation_errors;
            return;
        }
        o.trust = utc_valid ? trust_level::unauthenticated : trust_level::untrusted;
        o.tai_offset_valid = utc_valid;
        o.tai_offset_s = static_cast<int16_t>(offset_s);
        if (utc_valid)
        {
            o.leap = (flags & flag::leap61) != 0U   ? leap_indicator::insert
                     : (flags & flag::leap59) != 0U ? leap_indicator::remove
                                                    : leap_indicator::none;
        }
    }
    else
    {
        o.trust = trust_level::untrusted;
    }
    o.reference = realtime_time{nanoseconds{ref}};
    const auto acc = accuracy_bound(m_parent_announce.grandmaster_quality.clock_accuracy);
    o.root_error = acc ? acc.value() : m_cfg.unknown_accuracy_error;
    const uint32_t steps = m_parent_announce.steps_removed;
    o.stratum = (flags & flag::time_traceable) != 0U ? static_cast<uint8_t>(steps >= 14U ? 15U : steps + 1U)
                                                     : uint8_t{15};
    ++m_stats.observations;
    m_sink.on_observation(o);
}

void ordinary_clock::process_delay_resp(const message& m) noexcept
{
    if (m_state != port_state::uncalibrated && m_state != port_state::slave)
    {
        ++m_stats.wrong_state;
        return;
    }
    if (m.port != identity())
    {
        ++m_stats.delay_resp_unmatched;
        return;
    }
    if (!m_have_parent || m.hdr.source != m_parent)
    {
        ++m_stats.not_from_parent;
        return;
    }
    delay_request* req = nullptr;
    for (auto& r : m_delay_reqs)
    {
        if (r.used && r.t3_valid && r.sequence_id == m.hdr.sequence_id)
        {
            req = &r;
        }
    }
    if (req == nullptr)
    {
        ++m_stats.delay_resp_unmatched;
        return;
    }
    req->used = false;
    const auto t4 = m.timestamp.to_ns();
    const auto d = t4 ? e2e_path_delay(req->sync, req->t3, t4.value(), m.hdr.correction,
                                       m_cfg.frequency_tolerance_ppb)
                      : result<path_delay>{t4.error()};
    if (!d)
    {
        ++m_stats.delay_rejected;
        return;
    }
    m_delay_filter.push(d.value());
    m_delay = m_delay_filter.value();
    m_delay_valid = true;

    const int8_t li = m.hdr.log_message_interval;
    if (!m.hdr.has(flag::unicast) && li != m_log_min_delay_req_interval && log_interval_ok(li))
    {
        m_log_min_delay_req_interval = li;
    }
}

void ordinary_clock::process_delay_req(const message& m, const sync::endpoint& /*from*/,
                                       const sync::transport_timestamp& rx) noexcept
{
    if (m_state != port_state::master && m_state != port_state::grand_master)
    {
        ++m_stats.wrong_state;
        return;
    }
    if (m_cfg.delay != delay_mechanism::e2e)
    {
        ++m_stats.ignored;
        return;
    }
    const auto t = to_local(rx);
    const auto pt = t ? to_ptp_time(t.value()) : result<ptp_timestamp>{t.error()};
    if (!pt)
    {
        ++m_stats.missing_timestamp;
        return;
    }
    message r;
    r.hdr = make_header(message_type::delay_resp, m.hdr.sequence_id, m_cfg.log_min_delay_req_interval);
    r.hdr.domain = m.hdr.domain;
    r.hdr.correction = m.hdr.correction;
    r.timestamp = pt.value();
    r.port = m.hdr.source;
    transmit(r, m_cfg.general_destination, tx_kind::general, false);
}

void ordinary_clock::process_pdelay_req(const message& m, const sync::transport_timestamp& rx) noexcept
{
    if (m_cfg.delay != delay_mechanism::p2p)
    {
        ++m_stats.ignored;
        return;
    }
    const auto t = to_local(rx);
    const auto pt = t ? to_ptp_time(t.value()) : result<ptp_timestamp>{t.error()};
    if (!pt)
    {
        ++m_stats.missing_timestamp;
        return;
    }
    pdelay_response* slot = nullptr;
    for (auto& r : m_pdelay_resps)
    {
        if (!r.used && slot == nullptr)
        {
            slot = &r;
        }
    }
    if (slot == nullptr)
    {
        // Oldest outstanding response loses its follow-up.
        slot = &m_pdelay_resps[0];
        for (auto& r : m_pdelay_resps)
        {
            if (r.sent_at < slot->sent_at)
            {
                slot = &r;
            }
        }
        ++m_stats.tx_failures;
    }
    *slot = pdelay_response{};
    slot->used = true;
    slot->sequence_id = m.hdr.sequence_id;
    slot->requester = m.hdr.source;
    slot->correction = m.hdr.correction;
    slot->domain = m.hdr.domain;
    slot->transport_specific = m.hdr.transport_specific;
    slot->sent_at = now();

    message r;
    r.hdr = make_header(message_type::pdelay_resp, m.hdr.sequence_id, k_log_interval_unspecified);
    r.hdr.domain = m.hdr.domain;
    r.hdr.transport_specific = m.hdr.transport_specific;
    r.hdr.flags |= flag::two_step;
    r.timestamp = pt.value();
    r.port = m.hdr.source;
    if (transmit(r, m_cfg.pdelay_event_destination, tx_kind::pdelay_resp, true) != errc::ok)
    {
        slot->used = false;
    }
}

void ordinary_clock::process_pdelay_resp(const message& m, const sync::transport_timestamp& rx) noexcept
{
    if (m_cfg.delay != delay_mechanism::p2p)
    {
        ++m_stats.ignored;
        return;
    }
    const auto t4 = to_local(rx);
    if (!t4)
    {
        ++m_stats.missing_timestamp;
        return;
    }
    const auto st = m_pdelay.on_response(m, t4.value());
    if (st == peer_delay_initiator::status::multiple_responders)
    {
        ++m_stats.pdelay_multiple_responses;
    }
    else if (st == peer_delay_initiator::status::ignored)
    {
        ++m_stats.delay_resp_unmatched;
    }
    else if (st == peer_delay_initiator::status::complete)
    {
        finish_pdelay();
    }
}

void ordinary_clock::process_pdelay_resp_follow_up(const message& m) noexcept
{
    if (m_cfg.delay != delay_mechanism::p2p)
    {
        ++m_stats.ignored;
        return;
    }
    const auto st = m_pdelay.on_response_follow_up(m);
    if (st == peer_delay_initiator::status::ignored)
    {
        ++m_stats.delay_resp_unmatched;
    }
    else if (st == peer_delay_initiator::status::complete)
    {
        finish_pdelay();
    }
}

void ordinary_clock::finish_pdelay() noexcept
{
    const auto d = m_pdelay.take(m_cfg.frequency_tolerance_ppb);
    if (!d)
    {
        ++m_stats.delay_rejected;
        return;
    }
    m_peer_filter.push(d.value());
    m_peer_delay = m_peer_filter.value();
    m_peer_valid = true;
}

// ── transmit path ───────────────────────────────────────────────

header ordinary_clock::make_header(message_type t, uint16_t seq, int8_t log_interval) const noexcept
{
    header h;
    h.transport_specific = m_cfg.transport_specific;
    h.type = t;
    h.domain = m_cfg.domain;
    h.source = identity();
    h.sequence_id = seq;
    h.control = control_field(t);
    h.log_message_interval = log_interval;
    return h;
}

errc ordinary_clock::transmit(const message& m, const sync::endpoint& to, tx_kind kind, bool event) noexcept
{
    std::span<uint8_t> buf = event ? std::span<uint8_t>{m_event_buffer} : std::span<uint8_t>{m_general_buffer};
    const auto len = encode(m, buf);
    if (!len)
    {
        ++m_stats.send_failures;
        return len.error();
    }
    sync::tx_request req;
    req.destination = to;
    req.payload = buf.first(len.value());
    req.token = make_token(static_cast<uint8_t>(kind), m.hdr.sequence_id);
    req.want_tx_timestamp = event;
    const errc e = m_transport.send(req);
    if (e != errc::ok)
    {
        ++m_stats.send_failures;
        return e;
    }
    ++m_stats.tx[type_index(m.hdr.type)];
    return errc::ok;
}

void ordinary_clock::send_delay_req(const sync_sample& s) noexcept
{
    delay_request* slot = nullptr;
    for (auto& r : m_delay_reqs)
    {
        if (!r.used && slot == nullptr)
        {
            slot = &r;
        }
    }
    if (slot == nullptr)
    {
        // Replace the oldest outstanding request.
        slot = &m_delay_reqs[0];
        for (auto& r : m_delay_reqs)
        {
            if (r.sent_at < slot->sent_at)
            {
                slot = &r;
            }
        }
        ++m_stats.delay_timeouts;
    }
    const monotonic_time t = now();
    *slot = delay_request{};
    slot->used = true;
    slot->sequence_id = m_delay_seq++;
    slot->sent_at = t;
    slot->sync = s;
    m_delay_due = after(t, interval(m_log_min_delay_req_interval));

    message m;
    m.hdr = make_header(message_type::delay_req, slot->sequence_id, k_log_interval_unspecified);
    if (transmit(m, m_cfg.event_destination, tx_kind::delay_req, true) != errc::ok)
    {
        slot->used = false;
    }
}

void ordinary_clock::send_pdelay_req() noexcept
{
    const uint16_t seq = m_pdelay.begin_request();
    m_pdelay_sent_at = now();
    message m;
    m.hdr = make_header(message_type::pdelay_req, seq, k_log_interval_unspecified);
    if (transmit(m, m_cfg.pdelay_event_destination, tx_kind::pdelay_req, true) != errc::ok)
    {
        m_pdelay.abandon();
    }
}

int16_t ordinary_clock::utc_offset() const noexcept
{
    const chronos::clock_quality cq = m_clock.quality();
    return cq.tai_offset_valid ? cq.tai_offset_s : m_cfg.fallback_utc_offset_s;
}

uint16_t ordinary_clock::time_flags() const noexcept
{
    const chronos::clock_quality cq = m_clock.quality();
    uint16_t f = flag::ptp_timescale;
    if (cq.tai_offset_valid)
    {
        f |= flag::utc_offset_valid;
        if (cq.leap == leap_indicator::insert)
        {
            f |= flag::leap61;
        }
        else if (cq.leap == leap_indicator::remove)
        {
            f |= flag::leap59;
        }
    }
    if (cq.state == sync_state::synchronised)
    {
        f |= flag::time_traceable | flag::frequency_traceable;
    }
    return f;
}

result<ptp_timestamp> ordinary_clock::to_ptp_time(const local_timestamp& t) const noexcept
{
    const realtime_time rt = m_clock.to_realtime(t.time);
    int64_t ns = 0;
    if (core::add_overflows(rt.time_since_epoch().count(), int64_t{utc_offset()} * 1'000'000'000, ns))
    {
        return errc::overflow;
    }
    return ptp_timestamp::from_ns(nanoseconds{ns});
}

void ordinary_clock::send_announce() noexcept
{
    message m;
    m.hdr = make_header(message_type::announce, m_announce_tx_seq++, m_cfg.log_announce_interval);
    m.hdr.flags = time_flags();
    m.announce.current_utc_offset = utc_offset();
    m.announce.grandmaster_priority1 = m_cfg.priority1;
    m.announce.grandmaster_quality = m_cfg.quality;
    m.announce.grandmaster_priority2 = m_cfg.priority2;
    m.announce.grandmaster_identity = m_cfg.identity;
    m.announce.steps_removed = 0;
    m.announce.time_source = m_cfg.time_source;
    transmit(m, m_cfg.general_destination, tx_kind::general, false);
}

void ordinary_clock::send_sync() noexcept
{
    message m;
    m.hdr = make_header(message_type::sync, m_sync_tx_seq++, m_cfg.log_sync_interval);
    m.hdr.flags = static_cast<uint16_t>(time_flags() | flag::two_step);
    transmit(m, m_cfg.event_destination, tx_kind::sync, true);
}

void ordinary_clock::on_tx_complete(uint32_t token, errc status, const sync::transport_timestamp& tx_time) noexcept
{
    const auto kind = static_cast<tx_kind>(token >> 16);
    const auto seq = static_cast<uint16_t>(token & 0xFFFFU);
    if (status != errc::ok)
    {
        ++m_stats.tx_failures;
    }
    switch (kind)
    {
    case tx_kind::general: return;
    case tx_kind::delay_req:
    {
        for (auto& r : m_delay_reqs)
        {
            if (r.used && !r.t3_valid && r.sequence_id == seq)
            {
                const auto t3 = status == errc::ok ? to_local(tx_time) : result<local_timestamp>{status};
                if (!t3)
                {
                    if (status == errc::ok)
                    {
                        ++m_stats.missing_timestamp;
                    }
                    r.used = false;
                    return;
                }
                r.t3 = t3.value();
                r.t3_valid = true;
                return;
            }
        }
        return;
    }
    case tx_kind::pdelay_req:
    {
        const auto t1 = status == errc::ok ? to_local(tx_time) : result<local_timestamp>{status};
        if (!t1)
        {
            if (status == errc::ok)
            {
                ++m_stats.missing_timestamp;
            }
            m_pdelay.abandon();
            return;
        }
        if (m_pdelay.on_request_sent(seq, t1.value()) == peer_delay_initiator::status::complete)
        {
            finish_pdelay();
        }
        return;
    }
    case tx_kind::sync:
    {
        if (status != errc::ok || (m_state != port_state::master && m_state != port_state::grand_master))
        {
            return;
        }
        const auto t = to_local(tx_time);
        const auto pt = t ? to_ptp_time(t.value()) : result<ptp_timestamp>{t.error()};
        if (!pt)
        {
            ++m_stats.missing_timestamp;
            return;
        }
        message f;
        f.hdr = make_header(message_type::follow_up, seq, m_cfg.log_sync_interval);
        f.hdr.flags = time_flags();
        f.timestamp = pt.value();
        transmit(f, m_cfg.general_destination, tx_kind::general, false);
        return;
    }
    case tx_kind::pdelay_resp:
    {
        for (auto& r : m_pdelay_resps)
        {
            if (!r.used || r.sequence_id != seq)
            {
                continue;
            }
            r.used = false;
            if (status != errc::ok)
            {
                return;
            }
            const auto t = to_local(tx_time);
            const auto pt = t ? to_ptp_time(t.value()) : result<ptp_timestamp>{t.error()};
            if (!pt)
            {
                ++m_stats.missing_timestamp;
                return;
            }
            message f;
            f.hdr = make_header(message_type::pdelay_resp_follow_up, seq, k_log_interval_unspecified);
            f.hdr.domain = r.domain;
            f.hdr.transport_specific = r.transport_specific;
            f.hdr.correction = r.correction;
            f.timestamp = pt.value();
            f.port = r.requester;
            transmit(f, m_cfg.pdelay_general_destination, tx_kind::general, false);
            return;
        }
        return;
    }
    }
}

// ── timers ──────────────────────────────────────────────────────

monotonic_time ordinary_clock::next_deadline() const noexcept
{
    monotonic_time d = monotonic_time::max();
    const auto consider = [&d](bool armed, monotonic_time t) {
        if (armed && t < d)
        {
            d = t;
        }
    };
    consider(m_announce_timer, m_announce_deadline);
    consider(m_pdelay_timer, m_pdelay_deadline);
    consider(m_announce_tx_timer, m_announce_tx_deadline);
    consider(m_sync_tx_timer, m_sync_tx_deadline);
    for (const auto& r : m_delay_reqs)
    {
        consider(r.used, after(r.sent_at, m_cfg.delay_request_timeout));
    }
    return d;
}

void ordinary_clock::service() noexcept
{
    if (!m_attached)
    {
        return;
    }
    const monotonic_time t = now();
    for (auto& r : m_delay_reqs)
    {
        if (r.used && !(t < after(r.sent_at, m_cfg.delay_request_timeout)))
        {
            r.used = false;
            ++m_stats.delay_timeouts;
        }
    }
    if (m_pdelay_timer && !(t < m_pdelay_deadline))
    {
        m_pdelay_deadline = after(t, interval(m_cfg.log_min_pdelay_req_interval));
        send_pdelay_req();
    }
    if (m_announce_tx_timer && !(t < m_announce_tx_deadline))
    {
        m_announce_tx_deadline = after(t, interval(m_cfg.log_announce_interval));
        send_announce();
    }
    if (m_sync_tx_timer && !(t < m_sync_tx_deadline))
    {
        m_sync_tx_deadline = after(t, interval(m_cfg.log_sync_interval));
        send_sync();
    }
    if (m_announce_timer && !(t < m_announce_deadline))
    {
        ++m_stats.announce_timeouts;
        if (foreign_master* b = best(); b != nullptr)
        {
            b->count = 0;
        }
        m_announce_deadline = after(t, nanoseconds{interval(m_cfg.log_announce_interval).count() *
                                                   m_cfg.announce_receipt_timeout});
        m_best = -1;
        m_have_parent = false;
        m_delay_valid = false;
        m_delay_filter.reset();
        dispatch(fsm_event::announce_receipt_timeout, false);
    }
}

} // namespace chronos::ptp
