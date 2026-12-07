// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file persistent_state.hpp
/// @brief Versioned, CRC-protected, fixed-size record of last-known-good time and calibration
///        data, and a power-fail-safe two-slot store over injected byte storage.
///
/// Record layout, version 1 (k_record_size = 104 bytes, all fields little-endian):
///
/// | off | size | field |
/// |----:|----:|---|
/// |   0 | 4 | magic "CHRS" (0x43 0x48 0x52 0x53) |
/// |   4 | 2 | version (1) |
/// |   6 | 2 | record size (104) |
/// |   8 | 4 | sequence (wrap-around serial number, RFC 1982 style comparison) |
/// |  12 | 4 | flags (bit 0 last-known-good, 1 rtc-set, 2 rtc calibration, 3 clock calibration, 4
/// temperature, 5 TAI-UTC) | |  16 | 8 | last-known-good POSIX seconds (int64) | |  24 | 4 |
/// last-known-good nanoseconds | |  28 | 2 | temperature at calibration, 0.01 degC (int16) | |  30
/// | 2 | TAI - UTC seconds (int16) | |  32 | 8 | last-known-good uncertainty ns (int64) | |  40 | 8
/// | RTC last set POSIX seconds (int64) | |  48 | 4 | RTC last set nanoseconds | |  52 | 4 |
/// reserved (0) | |  56 | 8 | RTC set uncertainty ns (int64) | |  64 | 8 | RTC frequency offset,
/// ppb << 16 (int64; positive = RTC runs fast) | |  72 | 8 | RTC frequency uncertainty, ppb << 16 |
/// |  80 | 8 | clocksource frequency offset, ppb << 16 (as timekeeper::set_frequency) |
/// |  88 | 8 | clocksource frequency uncertainty, ppb << 16 |
/// |  96 | 4 | reserved (0) |
/// | 100 | 4 | CRC-32 (IEEE 802.3, reflected 0xEDB88320, init/xorout 0xFFFFFFFF) of bytes 0..99 |
///
/// Decoding rejects a bad magic, size or CRC (errc::malformed) and any other version
/// (errc::not_supported); fields of a decoded record are range-checked (errc::rejected).

#pragma once

#include "chronos/calendar/instant.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::rtc
{

inline constexpr std::size_t k_record_size = 104;
inline constexpr uint16_t k_record_version = 1;

/// @brief Persisted timekeeping state. Every group has its own validity flag.
struct persistent_state
{
    uint32_t sequence{0}; ///< Managed by persistent_store; ignored by encode().

    /// Latest realtime known to be correct (e.g. saved while synchronised). After a reboot the
    /// true time is at least this minus its uncertainty.
    bool last_known_good_valid{false};
    calendar::posix_instant last_known_good{};
    nanoseconds last_known_good_uncertainty{0};

    /// When the RTC was last set from a trusted realtime, and how accurately.
    bool rtc_set_valid{false};
    calendar::posix_instant rtc_last_set{};
    nanoseconds rtc_set_uncertainty{0};

    /// Measured RTC oscillator frequency error (positive = runs fast).
    bool rtc_calibration_valid{false};
    frequency_offset rtc_frequency{};
    frequency_offset rtc_frequency_uncertainty{};

    /// Measured clocksource frequency correction, as last applied by discipline.
    bool clock_calibration_valid{false};
    frequency_offset clock_frequency{};
    frequency_offset clock_frequency_uncertainty{};

    bool temperature_valid{false};
    int16_t temperature_centi_c{0}; ///< Temperature at which the calibrations were measured.

    bool tai_offset_valid{false};
    int16_t tai_minus_utc_s{0};

    [[nodiscard]] constexpr bool operator==(const persistent_state&) const noexcept = default;
};

using record_bytes = std::array<std::byte, k_record_size>;

/// @brief CRC-32 (IEEE 802.3) of @p data; check value of "123456789" is 0xCBF43926.
[[nodiscard]] uint32_t crc32(std::span<const std::byte> data) noexcept;

/// @brief Serialise @p state with sequence @p sequence.
/// @return errc::invalid_argument for out-of-range fields (negative uncertainty, ns >= 1e9).
[[nodiscard]] result<record_bytes> encode(const persistent_state& state,
                                          uint32_t sequence) noexcept;

/// @brief Parse and verify one record.
[[nodiscard]] result<persistent_state> decode(std::span<const std::byte> bytes) noexcept;

/// @brief Byte-addressed non-volatile storage (EEPROM, flash page, FRAM, backup registers,
///        a file, Atlas, ...). Implementations handle erase-before-write if needed.
///
/// Context: thread context; may block. Not re-entrant per instance.
class byte_storage
{
public:
    [[nodiscard]] virtual std::size_t size() const noexcept = 0;
    [[nodiscard]] virtual errc read(std::size_t offset, std::span<std::byte> out) noexcept = 0;
    [[nodiscard]] virtual errc write(std::size_t offset,
                                     std::span<const std::byte> data) noexcept = 0;

protected:
    ~byte_storage() = default;
};

/// @brief Two-slot store: each save() writes the slot not holding the newest valid record, so a
///        torn write never destroys the previous state. load() returns the newest valid
///        record. Occupies 2 * k_record_size bytes from @p base_offset.
///
/// Not thread-safe: serialise calls externally.
class persistent_store
{
public:
    persistent_store(byte_storage& storage, std::size_t base_offset = 0) noexcept;

    persistent_store(const persistent_store&) = delete;
    persistent_store& operator=(const persistent_store&) = delete;

    /// @return The newest valid record; errc::not_found when neither slot holds one;
    ///         errc::out_of_range when the storage is too small; storage errors as returned.
    [[nodiscard]] result<persistent_state> load() noexcept;

    /// @brief Write @p state as the next record. Sequence continues from the newest record
    ///        seen by load()/save() (load() first after boot to continue the sequence).
    [[nodiscard]] errc save(const persistent_state& state) noexcept;

private:
    byte_storage& m_storage;
    std::size_t m_base;
    uint32_t m_sequence{0};
    uint8_t m_newest_slot{1}; ///< Slot of the newest record; the next save goes to the other.
};

} // namespace chronos::rtc
