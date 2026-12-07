# PTP test vectors

## linuxptp captures (`linuxptp_*.json`)

Packets emitted by linuxptp `ptp4l` 4.0 (Debian package, `/usr/sbin/ptp4l -v` prints `4.0`),
captured on 2026-12-07 on a veth pair with one end in a network namespace, software
timestamping, using `tools/refgen/ptp_capture.py` (AF_PACKET socket, payload only):

| File | ptp4l configuration | Contents |
|---|---|---|
| `linuxptp_udp_e2e.json` | `ptp4l_udp_e2e_master.cfg` (in namespace) + `ptp4l_udp_e2e_slave.cfg` | UDP/IPv4 Announce, two-step Sync, Follow_Up, Delay_Req, Delay_Resp |
| `linuxptp_l2_p2p.json` | `ptp4l_l2_p2p_master.cfg` + `ptp4l_l2_p2p_slave.cfg` | Ethernet 0x88F7 Announce, Sync, Follow_Up, Pdelay_Req, Pdelay_Resp, Pdelay_Resp_Follow_Up from both ends |

Reproduce (root, iproute2):

```sh
ip netns add ptpns
ip link add vptpa type veth peer name vptpb
ip link set vptpb netns ptpns
ip link set vptpa up; ip netns exec ptpns ip link set vptpb up
ip addr add 10.99.0.1/24 dev vptpa; ip netns exec ptpns ip addr add 10.99.0.2/24 dev vptpb
ip netns exec ptpns ptp4l -i vptpb -f ptp4l_udp_e2e_master.cfg &
ptp4l -i vptpa -f ptp4l_udp_e2e_slave.cfg &
python3 tools/refgen/ptp_capture.py vptpa 8.5 linuxptp_udp_e2e.json
```

`ptp_golden_vectors.inc` is generated from these captures by `tools/refgen/ptp_golden_vectors.py`,
which extracts the expected field values with its own `struct.unpack` code (offsets from
Wireshark `packet-ptp.c`), independently of the C++ decoder. The captures are data produced by
running ptp4l; no linuxptp source is included.
