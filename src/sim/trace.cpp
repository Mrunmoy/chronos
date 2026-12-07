// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/trace.hpp"

#include "chronos/sim/engine.hpp"

#include <array>
#include <charconv>
#include <cstdio>

namespace chronos::sim
{

uint64_t fnv1a64(const std::string& text) noexcept
{
    uint64_t h = 0xCBF29CE484222325ULL;
    for (const char c : text)
    {
        h ^= static_cast<uint8_t>(c);
        h *= 0x100000001B3ULL;
    }
    return h;
}

trace_recorder::trace_recorder(std::string scenario, uint64_t seed)
    : m_scenario(std::move(scenario))
    , m_seed(seed)
{
}

std::string trace_recorder::format(const trace_value& value)
{
    std::array<char, 64> buf{};
    if (const auto* s = std::get_if<std::string>(&value))
    {
        return *s;
    }
    std::to_chars_result r{};
    if (const auto* i = std::get_if<int64_t>(&value))
    {
        r = std::to_chars(buf.data(), buf.data() + buf.size(), *i);
    }
    else if (const auto* u = std::get_if<uint64_t>(&value))
    {
        r = std::to_chars(buf.data(), buf.data() + buf.size(), *u);
    }
    else
    {
        r = std::to_chars(buf.data(), buf.data() + buf.size(), std::get<double>(value));
    }
    return std::string(buf.data(), r.ptr);
}

void trace_recorder::set_parameter(const std::string& key, const trace_value& value)
{
    if (key.find_first_of("=\n") != std::string::npos)
    {
        fatal("trace_recorder: parameter key must not contain '=' or newline");
    }
    m_parameters.emplace_back(key, format(value));
}

void trace_recorder::set_columns(std::vector<std::string> columns)
{
    if (!m_rows.empty())
    {
        fatal("trace_recorder: columns must be set before rows");
    }
    m_columns = std::move(columns);
}

void trace_recorder::add_row(std::initializer_list<trace_value> values)
{
    add_row(std::vector<trace_value>(values));
}

void trace_recorder::add_row(const std::vector<trace_value>& values)
{
    if (values.size() != m_columns.size())
    {
        fatal("trace_recorder: row width differs from column count");
    }
    std::string line;
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (i != 0U)
        {
            line += ',';
        }
        line += format(values[i]);
    }
    m_rows.push_back(std::move(line));
}

std::string trace_recorder::csv() const
{
    std::string out = "# chronos-sim trace v1\n# scenario=" + m_scenario +
                      "\n# seed=" + format(trace_value{m_seed}) + "\n";
    for (const auto& [key, value] : m_parameters)
    {
        out += "# " + key + "=" + value + "\n";
    }
    for (std::size_t i = 0; i < m_columns.size(); ++i)
    {
        out += (i == 0U ? "" : ",") + m_columns[i];
    }
    out += '\n';
    for (const std::string& row : m_rows)
    {
        out += row;
        out += '\n';
    }
    return out;
}

uint64_t trace_recorder::checksum() const
{
    return fnv1a64(csv());
}

errc trace_recorder::write(const std::string& path) const
{
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr)
    {
        return errc::unavailable;
    }
    const std::string text = csv();
    const std::size_t written = std::fwrite(text.data(), 1, text.size(), f);
    const bool closed = std::fclose(f) == 0;
    return (written == text.size() && closed) ? errc::ok : errc::unavailable;
}

} // namespace chronos::sim
