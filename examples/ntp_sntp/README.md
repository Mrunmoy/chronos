# ntp_sntp

Demonstrates NTP/SNTP **on-wire header encode and decode** only (no socket, no peer
exchange, no discipline loop). Useful for checking wire layout against RFC 5905 fields.

## Demonstrated scope

- Pack/unpack of the 48-byte NTP header
- Host-side compile and run via `ctest -L example`

## Not demonstrated

- Live SNTP/NTP client or server over UDP
- Authentication / NTS
- Servo or holdover driven by network observations

## Evidence class

**compile-tested** (host). Live peer exchange needs an integrator UDP transport.
