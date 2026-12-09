# ptp_bmca

Demonstrates Best Master Clock Algorithm **dataset comparison** via
`chronos::ptp::compare` (linuxptp-derived decision rules).

## Demonstrated scope

- Ranking two `defaultDS` / `portDS`-style datasets
- Host-side compile and run via `ctest -L example`

## Not demonstrated

- Full IEEE 1588-2019 state machines or announce/sync messaging
- Hardware timestamping / PHC
- Profile conformance (gPTP, power, telecom, …)

## Evidence class

**compile-tested** (host). No IEEE profile or PHC claim.
