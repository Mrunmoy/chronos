#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Write seed corpora for the PTP fuzzers from the linuxptp captures in src/ptp/tests/vectors.

    python3 fuzz/ptp/make_corpus.py
"""
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
VEC = os.path.join(HERE, '..', '..', 'src', 'ptp', 'tests', 'vectors')
ADVANCE_1S = bytes([1 | (22 << 3), 240])  # 240 << 22 ns ~= 1.007 s, then service()


def load(name):
    return [bytes.fromhex(p['payload']) for p in json.load(open(os.path.join(VEC, name)))]


def rx(b):
    return bytes([0, len(b)]) + b


def write(dirname, name, data):
    d = os.path.join(HERE, dirname)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, name), 'wb') as f:
        f.write(data)


def main():
    udp = load('linuxptp_udp_e2e.json')
    l2 = load('linuxptp_l2_p2p.json')
    for i, b in enumerate(udp + l2):
        write('corpus_decode', 'linuxptp_%02d' % i, b)

    # Slave-only E2E: announces qualify the master, then Sync/Follow_Up/Delay_Resp from the
    # same capture (the harness uses the captured slave's identity).
    script = bytes([0x10])
    for b in udp:
        t = b[0] & 0x0F
        if t == 0xB:
            script += rx(b) + ADVANCE_1S
        elif t in (0x0, 0x8):
            script += rx(b)
            if t == 0x8:
                script += bytes([2, 2, 0, 0])  # complete the Delay_Req just sent
        elif t == 0x9:
            script += rx(b)
    write('corpus_port', 'slave_e2e', script)

    # P2P: Pdelay_Req is sent on the first service(); captured responses use sequence 0.
    script = bytes([0x12]) + ADVANCE_1S + bytes([2, 2, 0, 0])
    for b in l2:
        script += rx(b)
        if (b[0] & 0x0F) == 0xB:
            script += ADVANCE_1S
    write('corpus_port', 'slave_p2p', script)

    # Master-capable clock that times out to MASTER and answers a Delay_Req.
    script = bytes([0x19]) + ADVANCE_1S * 4 + bytes([2, 2, 0, 0])
    script += rx([b for b in udp if (b[0] & 0x0F) == 0x1][0]) + ADVANCE_1S
    write('corpus_port', 'master', script)


if __name__ == '__main__':
    main()
