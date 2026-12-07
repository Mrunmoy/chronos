// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Decoder fuzzer: decode arbitrary bytes; anything accepted must re-encode to the same
// messageLength prefix and decode back to the same fields.

#include "chronos/ptp/message.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

using namespace chronos;
using namespace chronos::ptp;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::span<const uint8_t> in{data, size};
    message m;
    if (decode(in, m) != errc::ok)
    {
        return 0;
    }
    if (m.hdr.message_length > size || m.hdr.message_length < fixed_length(m.hdr.type))
    {
        std::abort();
    }
    // The TLV suffix decode accepted must iterate cleanly to its end.
    tlv_reader r{m.tlvs};
    tlv_view t;
    size_t consumed = 0;
    while (r.next(t))
    {
        consumed += 4U + t.value.size();
    }
    if (r.error() != errc::ok || consumed != m.tlvs.size())
    {
        std::abort();
    }
    static std::array<uint8_t, 65536> out{};
    const auto n = encode(m, out);
    if (!n.has_value() || n.value() != m.hdr.message_length)
    {
        std::abort();
    }
    message again;
    if (decode(std::span<const uint8_t>{out.data(), n.value()}, again) != errc::ok)
    {
        std::abort();
    }
    // Reserved octets are not preserved; every decoded field is.
    if (again.hdr.type != m.hdr.type || again.hdr.flags != m.hdr.flags ||
        again.hdr.correction != m.hdr.correction || again.hdr.source != m.hdr.source ||
        again.hdr.sequence_id != m.hdr.sequence_id || !(again.timestamp == m.timestamp) ||
        again.port != m.port || !(again.announce == m.announce) ||
        again.tlvs.size() != m.tlvs.size() ||
        (!m.tlvs.empty() && std::memcmp(again.tlvs.data(), m.tlvs.data(), m.tlvs.size()) != 0))
    {
        std::abort();
    }
    return 0;
}
