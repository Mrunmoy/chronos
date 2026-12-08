# Chronos coding standard

Chronos follows the ecosystem standard used by Charon, Iris and Atlas. `.clang-format` enforces
layout; this file is the source of truth for everything else.

## Language and library rules

- C++20. Library code under `src/` (except `src/sim`, `src/adapters/linux` and tests):
  no dynamic allocation, no exceptions (`-fno-exceptions`), no RTTI (`-fno-rtti`), no
  `std::function`, no hidden-allocation containers.
- Core modules use no operating-system API. Default bare-metal product builds use a hosted C++
  library (libstdc++ over newlib or picolibc) including `<chrono>`. Optional
  `CHRONOS_FREESTANDING=ON` (preset `freestanding-core`) builds with `-ffreestanding` and a Chronos
  duration/time_point shim instead of `<chrono>` (libstdc++ 13 marks `<chrono>` hosted-only).
  Allowed headers otherwise: `<cstdint>`, `<cstddef>`, `<cstring>`, `<atomic>`, `<array>`,
  `<span>`, `<chrono>` (hosted), `<ratio>`, `<limits>`, `<type_traits>`, `<bit>`, `<utility>`,
  `<concepts>`.
- Floating point only in modules that declare it optional (`CHRONOS_DISCIPLINE_FLOAT`) and never
  in the core read path.
- Every loop, queue, retry and table is bounded by a compile-time or caller-supplied capacity.
- Errors: return `chronos::errc` or `chronos::result<T>`; `[[nodiscard]]` on everything callers
  must inspect; never silence a result with `(void)`.
- Atomics always specify memory order.

## Naming (standard-library style)

| Element | Style | Example |
|---|---|---|
| Files, folders, namespaces | `snake_case` | `timekeeper.hpp`, `chronos::ntp` |
| Types, functions, variables | `snake_case` | `clock_quality`, `ticks_for()` |
| Private members | `m_` + `snake_case` | `m_shadow` |
| Constants | `k_` + `snake_case` | `k_ns_per_s` |
| Template parameters | `PascalCase` | `Capacity` |
| Macros (only when unavoidable) | `CHRONOS_` + `SCREAMING_SNAKE_CASE` | `CHRONOS_PORTABLE_U128` |
| Tests | `test_<component>.cpp` | `test_timekeeper.cpp` |

Units appear in names when not carried by the type (`timeout_ms`, `hz`).

## Files and layout

- SPDX MIT header (two lines) on every source, CMake, Python and shell file.
- `#pragma once`; file-level Doxygen `@file`/`@brief`; public declarations documented with
  ownership, context (thread/ISR) and timing rules. `.cpp` comments explain *why* only.
- Include order: own header, other `chronos` headers, external headers, standard headers.
- Class layout: public types, `static_assert`s, constants, constructors, deleted copy/move,
  public methods by section, protected virtuals, private helpers, data members.
- Section markers: `// ── lower-case title ───...`.
- Modules live in `src/<module>/` with `include/chronos/<module>/`, sources, and `tests/`.
  Each module produces `chronos::<module>` via `chronos_add_module()`.

## Tests

- GoogleTest, test-first. Every defect fix lands with a regression test.
- No real-time sleeps in tests: inject clocks and advance virtual time.
- Numerical code is checked against independent references (`tools/refgen/`).
- Concurrency code has stress tests that run clean under TSan.

## Commits

Short imperative messages. No AI attribution in code, docs, commits or PRs.
