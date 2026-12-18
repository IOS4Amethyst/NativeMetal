#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check emitted PM4 against Mesa's register database for one Adreno generation.

Reads the raw IB dwords that pm4_gen8_audit writes (--words-dir) and Mesa's
adreno/a6xx.xml (the pinned copy under cpp/pm4-a740/third_party), then reports:
  * register writes (PKT4, CP_CONTEXT_REG_BUNCH, CP_CONTEXT_REG_BUNCH2) to an
    offset that has no register on the target generation, and
  * writes to an offset whose register name differs between A7XX and the
    target (usually an A7XX offset that Gen8 reused for something else).

usage: pm4_regcheck.py [--gen A8XX] [--xml path/a6xx.xml] file.words...
"""
import argparse
import collections
import os
import struct
import sys
import xml.etree.ElementTree as ET

GENS = ["A6XX", "A7XX", "A8XX"]
HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_XML = os.path.join(HERE, "..", "..", "cpp", "pm4-a740", "third_party",
                           "mesa-registers", "xml", "adreno", "a6xx.xml")


def variant_ok(spec, gen):
    if not spec:
        return True
    gi = GENS.index(gen)
    for part in spec.split(","):
        part = part.strip()
        if part.endswith("-"):
            if gi >= GENS.index(part[:-1]):
                return True
        elif "-" in part:
            lo, hi = part.split("-")
            if GENS.index(lo) <= gi <= GENS.index(hi):
                return True
        elif part == gen:
            return True
    return False


def build_db(xml_path, gen):
    """offset -> name for every register valid on `gen` in domain A6XX."""
    root = ET.parse(xml_path).getroot()
    ns = ""
    if root.tag.startswith("{"):
        ns = root.tag[: root.tag.index("}") + 1]
    dom = None
    for d in root.iter(ns + "domain"):
        if d.get("name") == "A6XX":
            dom = d
            break
    regs = {}

    def walk(node, base, prefix, variants, stride_info):
        for ch in node:
            tag = ch.tag[len(ns):]
            v = ch.get("variants") or variants
            if not variant_ok(v, gen):
                continue
            if tag in ("reg32", "reg64"):
                off = base + int(ch.get("offset", "0"), 0)
                name = prefix + ch.get("name")
                width = 2 if tag == "reg64" else 1
                for rep in stride_info:
                    for w in range(width):
                        regs.setdefault(off + rep + w, name + ("" if w == 0 else "+1"))
            elif tag == "array":
                off = base + int(ch.get("offset", "0"), 0)
                stride = int(ch.get("stride", "1"), 0)
                length = int(ch.get("length", "1"), 0)
                name = prefix + ch.get("name") + "."
                reps = [r + i * stride for r in stride_info for i in range(length)]
                if not any(c.tag[len(ns):] in ("reg32", "reg64", "array", "stripe") for c in ch):
                    # Plain array of 32-bit registers (no inner <reg32>).
                    for rep in reps:
                        regs.setdefault(off + rep, name.rstrip("."))
                else:
                    walk(ch, off, name, v, reps)
            elif tag == "stripe":
                off = base + int(ch.get("offset", "0"), 0)
                walk(ch, off, prefix, v, stride_info)

    walk(dom, 0, "", None, [0])
    return regs


CP_CONTEXT_REG_BUNCH = 0x5C
CP_CONTEXT_REG_BUNCH2 = 0x5D


def decode(words):
    """Yield (dword index, register offset) for every register write."""
    i = 0
    n = len(words)
    while i < n:
        h = words[i]
        t = h >> 28
        if t == 4:
            cnt = h & 0x7F
            off = (h >> 8) & 0x7FFFF
            for k in range(cnt):
                yield i, off + k
            i += 1 + cnt
        elif t == 7:
            cnt = h & 0x3FFF
            op = (h >> 16) & 0x7F
            body = words[i + 1:i + 1 + cnt]
            if op == CP_CONTEXT_REG_BUNCH:
                for k in range(0, len(body) - 1, 2):
                    yield i, body[k]
            elif op == CP_CONTEXT_REG_BUNCH2:
                for k in range(2, len(body) - 1, 2):
                    yield i, body[k]
            i += 1 + cnt
        elif h == 0:
            i += 1
        else:
            yield i, None
            i += 1


def load_kmd_tables(path):
    """Kernel-owned registers and CP_PROTECT ranges from NativeAdrenoA810HwInit.h."""
    import re
    text = open(path).read()
    owned = {}
    m = re.search(r"NativeAdrenoA810NonCtxt\[\]\[3\]\s*=\s*\{(.*?)\};", text, re.S)
    if m:
        for off, name in re.findall(r"\{\s*(0x[0-9a-fA-F]+)\s*,[^}]*\}\s*,?\s*/\*\s*(\S+)", m.group(1)):
            owned[int(off, 16)] = name
    ranges = []
    m = re.search(r"NativeAdrenoA810Protect\[\]\[2\]\s*=\s*\{(.*?)\};", text, re.S)
    if m:
        for idx, val in re.findall(r"\{\s*(\d+)\s*,\s*(0x[0-9a-fA-F]+)\s*\}", m.group(1)):
            v = int(val, 16)
            base = v & 0x3FFFF
            length = (v >> 18) & 0x1FFF
            ranges.append((int(idx), base, base + length))
    return owned, ranges


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--gen", default="A8XX", choices=GENS)
    ap.add_argument("--xml", default=DEFAULT_XML)
    ap.add_argument("--kmd-header", help="NativeAdreno NativeAdrenoA810HwInit.h: also flag writes "
                    "to kernel-owned registers and CP_PROTECTed ranges")
    ap.add_argument("files", nargs="+")
    a = ap.parse_args()
    tgt = build_db(a.xml, a.gen)
    a7 = build_db(a.xml, "A7XX")
    owned, ranges = load_kmd_tables(a.kmd_header) if a.kmd_header else ({}, [])
    kmd_hits = collections.Counter()
    missing = collections.Counter()
    renamed = collections.Counter()
    garbage = 0
    total = 0
    for f in a.files:
        data = open(f, "rb").read()
        words = struct.unpack("<%dI" % (len(data) // 4), data)
        for idx, off in decode(words):
            if off is None:
                garbage += 1
                continue
            total += 1
            if off in owned:
                kmd_hits[(off, "kernel-owned " + owned[off])] += 1
            else:
                for idx, lo, hi in ranges:
                    if lo <= off <= hi:
                        kmd_hits[(off, "CP_PROTECT[%d] 0x%05x-0x%05x %s" % (idx, lo, hi, tgt.get(off, "?")))] += 1
                        break
            if off not in tgt:
                missing[(off, a7.get(off, "?"))] += 1
            elif a7.get(off) not in (None, tgt[off]):
                renamed[(off, a7[off], tgt[off])] += 1
    print("%d register writes checked, %d unknown packet headers" % (total, garbage))
    print("\n%d offsets with no %s register:" % (len(missing), a.gen))
    for (off, a7n), c in sorted(missing.items()):
        print("  0x%05x  %-40s x%d" % (off, a7n, c))
    print("\n%d offsets whose %s register differs from A7XX:" % (len(renamed), a.gen))
    for (off, a7n, tn), c in sorted(renamed.items()):
        print("  0x%05x  A7XX %-36s -> %s  x%d" % (off, a7n, tn, c))
    if a.kmd_header:
        print("\n%d offsets the kernel owns or protects:" % len(kmd_hits))
        for (off, why), c in sorted(kmd_hits.items()):
            print("  0x%05x  %s  x%d" % (off, why, c))
    return 1 if (missing or garbage or kmd_hits) else 0


if __name__ == "__main__":
    sys.exit(main())
