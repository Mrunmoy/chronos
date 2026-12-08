// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/nts_ke.hpp"

#include <cstring>

namespace chronos::ntp
{
namespace
{

[[nodiscard]] constexpr uint16_t rd16(std::span<const uint8_t> p) noexcept
{
    return static_cast<uint16_t>((uint16_t{p[0]} << 8) | uint16_t{p[1]});
}

void wr16(std::span<uint8_t> p, uint16_t v) noexcept
{
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    p[1] = static_cast<uint8_t>(v & 0xFFU);
}

[[nodiscard]] size_t aead_key_octets(uint16_t aead_id) noexcept
{
    // RFC 8915 §4.1 / IANA: AEAD_AES_SIV_CMAC_256 uses 32-octet keys per direction.
    if (aead_id == k_nts_aead_aes_siv_cmac_256)
    {
        return k_nts_ke_aes_siv_key_octets;
    }
    return 0;
}

} // namespace

errc nts_ke_append_record(std::span<uint8_t> out, size_t& length, bool critical, uint16_t type,
                          std::span<const uint8_t> body) noexcept
{
    if (body.size() > k_nts_ke_max_record_body || type > 0x7FFFU)
    {
        return errc::invalid_argument;
    }
    const size_t need = 4U + body.size();
    if (length > out.size() || out.size() - length < need)
    {
        return errc::no_resources;
    }
    const uint16_t type_field =
        static_cast<uint16_t>((critical ? 0x8000U : 0U) | (type & 0x7FFFU));
    wr16(out.subspan(length, 2), type_field);
    wr16(out.subspan(length + 2, 2), static_cast<uint16_t>(body.size()));
    if (!body.empty())
    {
        std::memcpy(out.data() + length + 4, body.data(), body.size());
    }
    length += need;
    return errc::ok;
}

result<nts_ke_record_view> nts_ke_parse_record(std::span<const uint8_t> in, size_t& offset) noexcept
{
    if (offset > in.size() || in.size() - offset < 4U)
    {
        return errc::malformed;
    }
    const uint16_t type_field = rd16(in.subspan(offset, 2));
    const uint16_t body_len = rd16(in.subspan(offset + 2, 2));
    if (body_len > k_nts_ke_max_record_body || in.size() - offset - 4U < body_len)
    {
        return errc::malformed;
    }
    nts_ke_record_view v;
    v.critical = (type_field & 0x8000U) != 0U;
    v.type = static_cast<uint16_t>(type_field & 0x7FFFU);
    v.body = in.subspan(offset + 4, body_len);
    offset += 4U + body_len;
    return v;
}

errc nts_ke_client_run(secure_stream& stream, nts_exporter& exporter, nts_aead_installer& installer,
                       nts_cookie_store& cookies, nts_ke_result& out,
                       std::span<const uint16_t> preferred_aeads) noexcept
{
    out = nts_ke_result{};
    std::array<uint16_t, 4> default_aeads{k_nts_aead_aes_siv_cmac_256, 0, 0, 0};
    std::span<const uint16_t> aeads = preferred_aeads.empty()
                                          ? std::span<const uint16_t>{default_aeads.data(), 1}
                                          : preferred_aeads;

    std::array<uint8_t, 512> req{};
    size_t req_len = 0;
    // Next Protocol Negotiation: NTPv4 (critical).
    std::array<uint8_t, 2> proto{};
    wr16(proto, k_nts_proto_ntpv4);
    if (const errc e =
            nts_ke_append_record(req, req_len, true, k_nts_ke_next_protocol, proto);
        e != errc::ok)
    {
        return e;
    }
    // AEAD Algorithm Negotiation (critical).
    std::array<uint8_t, 16> aead_body{};
    size_t aead_bytes = 0;
    for (uint16_t id : aeads)
    {
        if (id == 0 || aead_bytes + 2U > aead_body.size())
        {
            break;
        }
        wr16(std::span<uint8_t>{aead_body}.subspan(aead_bytes, 2), id);
        aead_bytes += 2U;
    }
    if (aead_bytes == 0U)
    {
        return errc::invalid_argument;
    }
    if (const errc e = nts_ke_append_record(req, req_len, true, k_nts_ke_aead_algo,
                                            std::span<const uint8_t>{aead_body.data(), aead_bytes});
        e != errc::ok)
    {
        return e;
    }
    if (const errc e = nts_ke_append_record(req, req_len, true, k_nts_ke_end_of_message, {});
        e != errc::ok)
    {
        return e;
    }
    if (const errc e = stream.write_all(std::span<const uint8_t>{req.data(), req_len});
        e != errc::ok)
    {
        return e;
    }

    // Read records until End of Message. Cap total response size.
    std::array<uint8_t, 2048> resp{};
    size_t resp_len = 0;
    bool saw_eom = false;
    bool saw_proto = false;
    bool saw_aead = false;
    while (!saw_eom)
    {
        if (resp_len + 4U > resp.size())
        {
            return errc::no_resources;
        }
        if (const errc e = stream.read_exact(std::span<uint8_t>{resp}.subspan(resp_len, 4));
            e != errc::ok)
        {
            return e;
        }
        const uint16_t body_len = rd16(std::span<const uint8_t>{resp}.subspan(resp_len + 2, 2));
        if (body_len > k_nts_ke_max_record_body || resp_len + 4U + body_len > resp.size())
        {
            return errc::malformed;
        }
        if (body_len != 0U)
        {
            if (const errc e =
                    stream.read_exact(std::span<uint8_t>{resp}.subspan(resp_len + 4, body_len));
                e != errc::ok)
            {
                return e;
            }
        }
        size_t off = resp_len;
        const auto rec =
            nts_ke_parse_record(std::span<const uint8_t>{resp.data(), resp_len + 4U + body_len}, off);
        if (!rec)
        {
            return rec.error();
        }
        resp_len = off;
        const nts_ke_record_view& v = rec.value();
        switch (v.type)
        {
        case k_nts_ke_end_of_message:
            if (!v.body.empty())
            {
                return errc::malformed;
            }
            saw_eom = true;
            break;
        case k_nts_ke_next_protocol:
            if (v.body.size() < 2U || (v.body.size() % 2U) != 0U)
            {
                return errc::malformed;
            }
            // Pick NTPv4 if offered.
            for (size_t i = 0; i + 1U < v.body.size(); i += 2U)
            {
                if (rd16(v.body.subspan(i, 2)) == k_nts_proto_ntpv4)
                {
                    out.next_protocol = k_nts_proto_ntpv4;
                    saw_proto = true;
                    break;
                }
            }
            if (!saw_proto && v.critical)
            {
                return errc::rejected;
            }
            break;
        case k_nts_ke_aead_algo:
            if (v.body.size() != 2U)
            {
                return errc::malformed;
            }
            out.aead_id = rd16(v.body);
            if (aead_key_octets(out.aead_id) == 0U)
            {
                return errc::rejected;
            }
            saw_aead = true;
            break;
        case k_nts_ke_new_cookie_ntp:
            if (v.body.empty())
            {
                return errc::malformed;
            }
            if (out.cookies < k_nts_ke_max_cookies)
            {
                if (cookies.put(v.body) == errc::ok)
                {
                    ++out.cookies;
                }
            }
            break;
        case k_nts_ke_ntp_server:
            if (v.body.empty() || v.body.size() >= out.server_name.size())
            {
                return errc::malformed;
            }
            std::memcpy(out.server_name.data(), v.body.data(), v.body.size());
            out.server_name[v.body.size()] = '\0';
            out.has_server_name = true;
            break;
        case k_nts_ke_ntp_port:
            if (v.body.size() != 2U)
            {
                return errc::malformed;
            }
            out.ntp_port = rd16(v.body);
            break;
        case k_nts_ke_error:
            return errc::rejected;
        case k_nts_ke_warning:
            break; // ignore
        default:
            if (v.critical)
            {
                return errc::rejected;
            }
            break;
        }
    }
    if (!saw_eom || !saw_proto || !saw_aead || out.cookies == 0U)
    {
        return errc::rejected;
    }

    const size_t key_len = aead_key_octets(out.aead_id);
    std::array<uint8_t, 4> ctx{};
    wr16(std::span<uint8_t>{ctx}.subspan(0, 2), out.next_protocol);
    wr16(std::span<uint8_t>{ctx}.subspan(2, 2), out.aead_id);
    std::array<uint8_t, 64> key_material{};
    if (key_len * 2U > key_material.size())
    {
        return errc::invalid_argument;
    }
    if (const errc e = exporter.export_keys(ctx, std::span<uint8_t>{key_material.data(), key_len * 2U});
        e != errc::ok)
    {
        return e;
    }
    return installer.install(out.aead_id, std::span<const uint8_t>{key_material.data(), key_len},
                             std::span<const uint8_t>{key_material.data() + key_len, key_len});
}

} // namespace chronos::ntp
