// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file trace.hpp
/// @brief CSV trace recorder for reproducible simulation runs.
///
/// Output format (version 1):
/// @code
///   # chronos-sim trace v1
///   # scenario=<name>
///   # seed=<decimal seed>
///   # <key>=<value>            (parameters, in the order they were set)
///   <column>,<column>,...
///   <value>,<value>,...
/// @endcode
/// Integers are written in decimal; doubles with std::to_chars shortest round-trip form, which
/// the C++ standard fully specifies, so identical runs produce byte-identical files on every
/// platform. checksum() is FNV-1a 64 over the exact CSV text.

#pragma once

#include "chronos/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace chronos::sim
{

using trace_value = std::variant<int64_t, uint64_t, double, std::string>;

class trace_recorder
{
public:
    trace_recorder(std::string scenario, uint64_t seed);

    /// @brief Record a run parameter. Keys must not contain '=' or newlines.
    void set_parameter(const std::string& key, const trace_value& value);

    /// @brief Define the columns. Must be called before the first row; fatal afterwards.
    void set_columns(std::vector<std::string> columns);

    /// @brief Append a row; fatal if the number of values differs from the column count.
    void add_row(std::initializer_list<trace_value> values);
    void add_row(const std::vector<trace_value>& values);

    [[nodiscard]] std::string csv() const;
    [[nodiscard]] uint64_t checksum() const;
    [[nodiscard]] std::size_t rows() const noexcept
    {
        return m_rows.size();
    }
    [[nodiscard]] uint64_t seed() const noexcept
    {
        return m_seed;
    }

    /// @brief Write csv() to @p path. @return errc::unavailable if the file cannot be written.
    [[nodiscard]] errc write(const std::string& path) const;

    /// @brief Format one value exactly as it appears in the CSV.
    [[nodiscard]] static std::string format(const trace_value& value);

private:
    std::string m_scenario;
    uint64_t m_seed;
    std::vector<std::pair<std::string, std::string>> m_parameters;
    std::vector<std::string> m_columns;
    std::vector<std::string> m_rows;
};

/// @brief FNV-1a 64-bit hash of @p text.
[[nodiscard]] uint64_t fnv1a64(const std::string& text) noexcept;

} // namespace chronos::sim
