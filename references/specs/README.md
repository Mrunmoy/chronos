# Reference specifications

Copies of the publicly redistributable sources listed in `tools/specs/manifest.json`, so the
references used by Chronos stay available. Each file is unmodified; the manifest records its origin
URL, revision and SHA-256 (`tools/specs/fetch.py --verify --cache-dir references/specs` checks them).

These are reference material only. None of their text or code is part of Chronos or covered by its
MIT licence; each keeps its own terms (below). GPL-licensed items (Linux documentation, the Wireshark
dissector) are here for reading; no code from them is copied into Chronos.

Sources whose terms do not allow redistribution (POSIX, Arm architecture manuals, ITU-R, ISO C/C++
working drafts) and paywalled standards (IEEE 1588, IEEE 802.1AS, NMEA 0183, ISO 8601) are not
included; fetch them with `tools/specs/fetch.py`.

| Manifest id | Revision | Terms |
|---|---|---|
| `rfc5905` | RFC 5905, June 2010 (Proposed Standard) | IETF Trust |
| `rfc1305` | RFC 1305, March 1992 (Historic) | IETF Trust |
| `rfc2030` | RFC 2030, October 1996 (Informational) | IETF Trust |
| `rfc4330` | RFC 4330, February 2006 (Informational) | IETF Trust |
| `rfc7822` | RFC 7822, March 2016 (Proposed Standard) | IETF Trust |
| `rfc8573` | RFC 8573, June 2019 (Proposed Standard) | IETF Trust |
| `rfc9109` | RFC 9109, August 2021 (Proposed Standard) | IETF Trust |
| `rfc9748` | RFC 9748, March 2025 (Proposed Standard) | IETF Trust |
| `rfc9769` | RFC 9769, May 2025 (Proposed Standard) | IETF Trust |
| `rfc10030` | RFC 10030, August 2026 (Proposed Standard) | IETF Trust |
| `rfc8633` | RFC 8633, July 2019 (Best Current Practice) | IETF Trust |
| `rfc8915` | RFC 8915, October 2020 (Proposed Standard) | IETF Trust |
| `rfc5906` | RFC 5906, June 2010 (Informational) | IETF Trust |
| `rfc7821` | RFC 7821, March 2016 (Experimental) | IETF Trust |
| `rfc7384` | RFC 7384, October 2014 (Informational) | IETF Trust |
| `rfc8877` | RFC 8877, September 2020 (Informational) | IETF Trust |
| `rfc2783` | RFC 2783, March 2000 (Informational) | IETF Trust |
| `rfc3339` | RFC 3339, July 2002 (Proposed Standard) | IETF Trust |
| `rfc9557` | RFC 9557, April 2024 (Proposed Standard) | IETF Trust |
| `iana-leap-seconds` | tzdb 2026f copy (pinned) and live data.iana.org copy; both: last leap second 2017-01-01, file updated per Bulletin C 72, expires 28 June 2027 | Public domain (tz project) |
| `iers-bulletin-c` | Bulletin C 72, Paris 06 July 2026 (no leap second at end of December 2026) | IERS products are freely available |
| `linux-docs` | torvalds/linux tag v7.3 (commit c03c1a14507dfaf8b856c2608f9ac216021fc222) | GPL-2.0 documentation. Behavioural reference only |
| `minix3-clock` | github.com/Stichting-MINIX-Research-Foundation/minix master at 4db99f4012570a577414fe2a43697b2f239b699e | BSD-style licence (see cached LICENSE) |
| `is-gps-200` | IS-GPS-200 Revision N, August 2022 (incorporates IRN-IS-200M-001) | Distribution Statement A: approved for public release, unlimited. |
| `gpsd-docs` | gitlab.com/gpsd/gpsd tag release-3.28 (commit 2c4090e5def236ce9437c7972cc5ba8a530b3e28) | gpsd documentation (BSD-2-Clause project) |
| `rfc8173` | RFC 8173, June 2017 (Informational) | IETF Trust |
| `rfc8575` | RFC 8575, May 2019 (Proposed Standard) | IETF Trust |
| `draft-ietf-ntp-data-minimization` | draft-ietf-ntp-data-minimization-04 (expired 2019-09-26) | IETF Trust |
| `wireshark-packet-ptp` | master as fetched 2026-12-07 (no commit recorded; identified by sha256) | GPL-2.0-or-later source |
