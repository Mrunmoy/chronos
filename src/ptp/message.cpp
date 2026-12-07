// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ptp/message.hpp"

#include <cstring>

namespace chronos::ptp
{
namespace
{

// ── big-endian access; callers have already bounds-checked the offsets ──

[[nodiscard]] uint16_t get16(const uint8_t* p) noexcept
{
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

[[nodiscard]] uint32_t get32(const uint8_t* p) noexcept
{
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
}

[[nodiscard]] uint64_t get64(const uint8_t* p) noexcept
{
    return (uint64_t{get32(p)} << 32) | uint64_t{get32(p + 4)};
}

void put16(uint8_t* p, uint16_t v) noexcept
{
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}

void put32(uint8_t* p, uint32_t v) noexcept
{
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

void put64(uint8_t* p, uint64_t v) noexcept
{
    put32(p, static_cast<uint32_t>(v >> 32));
    put32(p + 4, static_cast<uint32_t>(v));
}

[[nodiscard]] ptp_timestamp get_timestamp(const uint8_t* p) noexcept
{
    return ptp_timestamp{(uint64_t{get16(p)} << 32) | uint64_t{get32(p + 2)}, get32(p + 6)};
}

void put_timestamp(uint8_t* p, const ptp_timestamp& t) noexcept
{
    put16(p, static_cast<uint16_t>(t.seconds >> 32));
    put32(p + 2, static_cast<uint32_t>(t.seconds));
    put32(p + 6, t.nanoseconds);
}

[[nodiscard]] port_identity get_port_identity(const uint8_t* p) noexcept
{
    port_identity id;
    std::memcpy(id.clock.bytes.data(), p, 8);
    id.port_number = get16(p + 8);
    return id;
}

void put_port_identity(uint8_t* p, const port_identity& id) noexcept
{
    std::memcpy(p, id.clock.bytes.data(), 8);
    put16(p + 8, id.port_number);
}

[[nodiscard]] bool carries_timestamp(message_type t) noexcept
{
    return t != message_type::signaling && t != message_type::management;
}

[[nodiscard]] bool carries_port(message_type t) noexcept
{
    switch (t)
    {
    case message_type::delay_resp:
    case message_type::pdelay_resp:
    case message_type::pdelay_resp_follow_up:
    case message_type::signaling:
    case message_type::management: return true;
    default: return false;
    }
}

[[nodiscard]] size_t port_offset(message_type t) noexcept
{
    return (t == message_type::signaling || t == message_type::management) ? 34U : 44U;
}

} // namespace

bool tlv_reader::next(tlv_view& out) noexcept
{
    if (m_rest.empty() || m_error != errc::ok)
    {
        return false;
    }
    if (m_rest.size() < 4U)
    {
        m_error = errc::malformed;
        return false;
    }
    const uint16_t type = get16(m_rest.data());
    const uint16_t length = get16(m_rest.data() + 2);
    if ((length % 2U) != 0U || length > m_rest.size() - 4U)
    {
        m_error = errc::malformed;
        return false;
    }
    out.type = type;
    out.value = m_rest.subspan(4U, length);
    m_rest = m_rest.subspan(4U + length);
    return true;
}

errc validate_tlvs(std::span<const uint8_t> suffix) noexcept
{
    tlv_reader r{suffix};
    tlv_view v;
    // Each iteration consumes at least four octets, so the loop is bounded by suffix.size()/4.
    while (r.next(v))
    {
    }
    return r.error();
}

errc decode(std::span<const uint8_t> data, message& out) noexcept
{
    if (data.size() < k_header_size)
    {
        return errc::malformed;
    }
    const uint8_t* p = data.data();
    if ((p[1] & 0x0FU) != k_version_major)
    {
        return errc::not_supported;
    }
    const uint8_t raw_type = p[0] & 0x0FU;
    if (!is_known_message_type(raw_type))
    {
        return errc::malformed;
    }
    header& h = out.hdr;
    h.transport_specific = static_cast<uint8_t>(p[0] >> 4);
    h.type = static_cast<message_type>(raw_type);
    h.version = p[1] & 0x0FU;
    h.minor_version = static_cast<uint8_t>(p[1] >> 4);
    h.message_length = get16(p + 2);
    h.domain = p[4];
    h.minor_sdo_id = p[5];
    h.flags = get16(p + 6);
    h.correction = time_interval{static_cast<int64_t>(get64(p + 8))};
    h.message_type_specific = get32(p + 16);
    h.source = get_port_identity(p + 20);
    h.sequence_id = get16(p + 30);
    h.control = p[32];
    h.log_message_interval = static_cast<int8_t>(p[33]);

    const size_t fixed = fixed_length(h.type);
    if (h.message_length < fixed || h.message_length > data.size())
    {
        return errc::malformed;
    }

    out.timestamp = {};
    out.port = {};
    out.announce = {};
    out.management = {};
    if (carries_timestamp(h.type))
    {
        out.timestamp = get_timestamp(p + 34);
        if (!out.timestamp.valid())
        {
            return errc::malformed;
        }
    }
    if (carries_port(h.type))
    {
        out.port = get_port_identity(p + port_offset(h.type));
    }
    if (h.type == message_type::announce)
    {
        announce_body& a = out.announce;
        a.current_utc_offset = static_cast<int16_t>(get16(p + 44));
        a.grandmaster_priority1 = p[47];
        a.grandmaster_quality.clock_class = p[48];
        a.grandmaster_quality.clock_accuracy = p[49];
        a.grandmaster_quality.offset_scaled_log_variance = get16(p + 50);
        a.grandmaster_priority2 = p[52];
        std::memcpy(a.grandmaster_identity.bytes.data(), p + 53, 8);
        a.steps_removed = get16(p + 61);
        a.time_source = p[63];
    }
    else if (h.type == message_type::management)
    {
        out.management.starting_boundary_hops = p[44];
        out.management.boundary_hops = p[45];
        out.management.action = p[46] & 0x0FU;
    }

    out.tlvs = data.subspan(fixed, h.message_length - fixed);
    return validate_tlvs(out.tlvs);
}

result<size_t> encode(const message& msg, std::span<uint8_t> out) noexcept
{
    const header& h = msg.hdr;
    if (!is_known_message_type(static_cast<uint8_t>(h.type)))
    {
        return errc::invalid_argument;
    }
    const size_t fixed = fixed_length(h.type);
    const size_t total = fixed + msg.tlvs.size();
    if (total > 0xFFFFU || validate_tlvs(msg.tlvs) != errc::ok)
    {
        return errc::invalid_argument;
    }
    if (carries_timestamp(h.type) && !msg.timestamp.valid())
    {
        return errc::invalid_argument;
    }
    if (out.size() < total)
    {
        return errc::no_resources;
    }
    uint8_t* p = out.data();
    std::memset(p, 0, fixed);
    p[0] = static_cast<uint8_t>(((h.transport_specific & 0x0FU) << 4) | static_cast<uint8_t>(h.type));
    p[1] = static_cast<uint8_t>(((h.minor_version & 0x0FU) << 4) | (h.version & 0x0FU));
    put16(p + 2, static_cast<uint16_t>(total));
    p[4] = h.domain;
    p[5] = h.minor_sdo_id;
    put16(p + 6, h.flags);
    put64(p + 8, static_cast<uint64_t>(h.correction.scaled_ns));
    put32(p + 16, h.message_type_specific);
    put_port_identity(p + 20, h.source);
    put16(p + 30, h.sequence_id);
    p[32] = h.control;
    p[33] = static_cast<uint8_t>(h.log_message_interval);

    if (carries_timestamp(h.type))
    {
        put_timestamp(p + 34, msg.timestamp);
    }
    if (carries_port(h.type))
    {
        put_port_identity(p + port_offset(h.type), msg.port);
    }
    if (h.type == message_type::announce)
    {
        const announce_body& a = msg.announce;
        put16(p + 44, static_cast<uint16_t>(a.current_utc_offset));
        p[47] = a.grandmaster_priority1;
        p[48] = a.grandmaster_quality.clock_class;
        p[49] = a.grandmaster_quality.clock_accuracy;
        put16(p + 50, a.grandmaster_quality.offset_scaled_log_variance);
        p[52] = a.grandmaster_priority2;
        std::memcpy(p + 53, a.grandmaster_identity.bytes.data(), 8);
        put16(p + 61, a.steps_removed);
        p[63] = a.time_source;
    }
    else if (h.type == message_type::management)
    {
        p[44] = msg.management.starting_boundary_hops;
        p[45] = msg.management.boundary_hops;
        p[46] = msg.management.action & 0x0FU;
    }
    if (!msg.tlvs.empty())
    {
        std::memcpy(p + fixed, msg.tlvs.data(), msg.tlvs.size());
    }
    return total;
}

} // namespace chronos::ptp
