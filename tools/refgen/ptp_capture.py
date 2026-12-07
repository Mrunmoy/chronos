#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
# Capture PTP payloads (UDP 319/320 or EtherType 0x88F7) on an interface for N seconds.
import json
import socket
import struct
import sys
import time

iface, secs, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.ntohs(0x0003))
s.bind((iface, 0))
s.settimeout(0.2)
end = time.time() + secs
pkts = []
while time.time() < end:
    try:
        data, addr = s.recvfrom(2048)
    except socket.timeout:
        continue
    et = struct.unpack('!H', data[12:14])[0]
    if et == 0x88F7:
        pkts.append({'transport': 'l2', 'dir': addr[2], 'dst': data[0:6].hex(), 'payload': data[14:].hex()})
    elif et == 0x0800 and data[23] == 17:
        ihl = (data[14] & 0x0F) * 4
        u = 14 + ihl
        sp, dp, ln = struct.unpack('!HHH', data[u:u + 6])
        if dp in (319, 320):
            pkts.append({'transport': 'udp4', 'dport': dp, 'dir': addr[2], 'payload': data[u + 8:u + ln].hex()})
json.dump(pkts, open(out, 'w'), indent=1)
print(len(pkts), 'packets')
