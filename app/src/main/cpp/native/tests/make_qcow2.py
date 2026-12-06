#!/usr/bin/env python3
"""Writes QCOW2 test images and the raw disk each one must convert to (tests/test_qcow2.c).

Covers: version 2 and 3, 4 KB and 64 KB clusters, plain, deflate-compressed, zero-flagged (v3), unallocated and
allocated-but-zero clusters, a whole unallocated L2 range, and a disk size that ends inside a cluster.
usage: make_qcow2.py <out-dir>        SPDX-License-Identifier: GPL-2.0-or-later
"""
import os
import random
import struct
import sys
import zlib


def build(path, version, cluster_bits, size, clusters):
    """clusters: {guest_cluster_index: ('data'|'zlib'|'zero'|'zeros', bytes|None)}"""
    cs = 1 << cluster_bits
    l2e = cs // 8
    l1_size = (size + cs * l2e - 1) // (cs * l2e)
    f = bytearray(cs * 3)  # header, (refcount table placeholder), L1
    l1_off = cs * 2
    l1 = [0] * l1_size
    l2s = {}
    raw = bytearray(size)

    def alloc(n):
        f.extend(b"\0" * (-len(f) % cs))  # L2 tables and data clusters are cluster aligned
        off = len(f)
        f.extend(b"\0" * n)
        return off

    for gi, (kind, data) in sorted(clusters.items()):
        l1i, l2i = divmod(gi, l2e)
        if l1i not in l2s:
            l2s[l1i] = alloc(cs)
            l1[l1i] = l2s[l1i] | (1 << 63)
        gpos = gi * cs
        n = min(cs, size - gpos)
        if kind == "data" or kind == "zeros":
            host = alloc(cs)
            body = data if kind == "data" else bytes(cs)
            f[host:host + cs] = body
            entry = host | (1 << 63)
            raw[gpos:gpos + n] = body[:n]
        elif kind == "zlib":
            c = zlib.compressobj(9, zlib.DEFLATED, -12)
            packed = c.compress(data) + c.flush()
            host = len(f) + 3  # not sector aligned, as QEMU packs them
            f.extend(b"\0" * 3 + packed + b"\0" * 512)
            sectors = (host + len(packed) + 511) // 512 - host // 512
            x = 62 - (cluster_bits - 8)
            entry = (1 << 62) | ((sectors - 1) << x) | host
            raw[gpos:gpos + n] = data[:n]
        elif kind == "zero":
            entry = 1  # v3 zero flag, no allocation
        struct.pack_into(">Q", f, l2s[l1i] + l2i * 8, entry)
    struct.pack_into(">%dQ" % l1_size, f, l1_off, *l1)
    hdr = struct.pack(">4sIQIIQIIQQIIQ", b"QFI\xfb", version, 0, 0, cluster_bits, size, 0, l1_size, l1_off,
                      cs, 1, 0, 0)
    if version == 3:
        hdr += struct.pack(">QQQII", 0, 0, 0, 4, 104)
    f[0:len(hdr)] = hdr
    open(path, "wb").write(f)
    open(path + ".raw", "wb").write(raw)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    rnd = random.Random(1234)
    for version in (2, 3):
        for bits in (12, 16):
            cs = 1 << bits
            l2e = cs // 8
            size = cs * l2e * 2 + cs * 5 + 1536  # three L1 entries, the last cluster cut short (whole sectors, as QEMU sizes are)
            text = bytes((i * 7 + 3) & 0xFF for i in range(cs))  # compresses
            noise = bytes(rnd.getrandbits(8) for _ in range(cs))
            clusters = {0: ("data", noise), 1: ("zlib", text), 2: ("zeros", None), 4: ("zlib", noise[::-1]),
                        l2e + 3: ("data", text),  # second L2 table
                        l2e * 2 + 5: ("data", noise)}  # the last, partial cluster
            if version == 3:
                clusters[3] = ("zero", None)
            build(os.path.join(out, "v%d_c%d.qcow2" % (version, bits)), version, bits, size, clusters)
    print("wrote test images to", out)


main()
