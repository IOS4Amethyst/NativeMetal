#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Static Gen8 audit of the PM4 emitter sources.

Lists every register the C++ sources name, in each of the three styles they
use, that would be wrong when the same code is built for A8XX:
  * NAME(NM_PM4_CHIP, ...) / __NAME<NM_PM4_CHIP>: register absent on A8XX
    (Mesa's builder asserts "invalid variant" and returns register 0);
  * A6XX_NAME(...) and REG_A6XX_NAME / REG_A7XX_NAME: fixed A6XX/A7XX
    offset that A8XX moved, reused or dropped.
Each hit prints file:line so it can be guarded with NM_PM4_IS_GEN8.

usage: pm4_static_audit.py [--src DIR] [--include-guarded]
"""
import argparse
import collections
import os
import re
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pm4_regcheck import DEFAULT_XML, variant_ok  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "..", "cpp", "pm4-a740")


def name_map(xml_path, gen):
    root = ET.parse(xml_path).getroot()
    ns = root.tag[: root.tag.index("}") + 1] if root.tag.startswith("{") else ""
    dom = next(d for d in root.iter(ns + "domain") if d.get("name") == "A6XX")
    out = {}

    def walk(node, base, prefix, variants):
        for ch in node:
            tag = ch.tag[len(ns):]
            v = ch.get("variants") or variants
            if not variant_ok(v, gen):
                continue
            if tag in ("reg32", "reg64"):
                nm = prefix + ch.get("name")
                out.setdefault(nm, base + int(ch.get("offset", "0"), 0))
            elif tag == "array":
                walk(ch, base + int(ch.get("offset", "0"), 0), prefix + ch.get("name") + "_", v)
            elif tag == "stripe":
                walk(ch, base + int(ch.get("offset", "0"), 0), prefix, v)

    walk(dom, 0, "", None)
    return out


def guarded_lines(text):
    """Line numbers inside an `#if NM_PM4_IS_GEN8` ... #else branch for gen7-only code
    or inside `#if !NM_PM4_IS_GEN8` blocks (code the gen8 build never sees)."""
    hidden = set()
    stack = []  # each: (kind, hidden_now)
    for i, line in enumerate(text.splitlines(), 1):
        s = line.strip()
        if s.startswith("#if"):
            if re.match(r"#if\s+!\s*NM_PM4_IS_GEN8\b", s) or re.match(r"#if\s+NM_PM4_GEN\s*==\s*7\b", s):
                stack.append(("gen7", True))
            elif re.match(r"#if\s+NM_PM4_IS_GEN8\b", s):
                stack.append(("gen8", False))
            else:
                stack.append(("other", None))
        elif s.startswith("#else") and stack:
            k, h = stack[-1]
            if k == "gen8":
                stack[-1] = (k, True)
            elif k == "gen7":
                stack[-1] = (k, False)
        elif s.startswith("#endif") and stack:
            stack.pop()
        if any(h for _, h in stack if h):
            hidden.add(i)
    return hidden


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=SRC)
    ap.add_argument("--xml", default=DEFAULT_XML)
    ap.add_argument("--include-guarded", action="store_true")
    a = ap.parse_args()
    a7 = name_map(a.xml, "A7XX")
    a8 = name_map(a.xml, "A8XX")
    a6 = name_map(a.xml, "A6XX")
    files = []
    for sub in ("src", "include/pm4_a740"):
        d = os.path.join(a.src, sub)
        files += [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.endswith((".cpp", ".hpp", ".h"))]
    pat_tmpl = re.compile(r"\b(?:__)?([A-Z][A-Z0-9_]+)\s*(?:\(\s*NM_PM4_CHIP\b|<\s*NM_PM4_CHIP\s*>)")
    pat_a6 = re.compile(r"(?<![A-Za-z0-9_])A6XX_([A-Z][A-Z0-9_]+)\s*\(")
    pat_reg = re.compile(r"\bREG_A([678])XX_([A-Z][A-Z0-9_]+)")
    hits = collections.OrderedDict()

    def add(kind, name, why, path, ln):
        hits.setdefault((kind, name, why), []).append("%s:%d" % (os.path.relpath(path, a.src), ln))

    for path in files:
        text = open(path, encoding="utf-8").read()
        hidden = set() if a.include_guarded else guarded_lines(text)
        for ln, line in enumerate(text.splitlines(), 1):
            if ln in hidden:
                continue
            code = line.split("//")[0]
            for m in pat_tmpl.finditer(code):
                nm = m.group(1)
                if nm in a7 or nm in a6:
                    if nm not in a8:
                        add("builder", nm, "no A8XX register", path, ln)
            for m in pat_a6.finditer(code):
                nm = m.group(1)
                base = None
                if nm in a6 or nm in a7:
                    base = a6.get(nm, a7.get(nm))
                else:
                    continue
                if nm not in a8:
                    add("A6XX_", nm, "no A8XX register (fixed offset 0x%04x)" % base, path, ln)
                elif a8[nm] != base:
                    add("A6XX_", nm, "A8XX moved 0x%04x -> 0x%04x" % (base, a8[nm]), path, ln)
            for m in pat_reg.finditer(code):
                g, nm = m.group(1), m.group(2)
                src = {"6": a6, "7": a7, "8": a8}[g]
                if nm not in src:
                    continue
                base = src[nm]
                if nm not in a8:
                    add("REG_", "A%sXX_%s" % (g, nm), "no A8XX register (0x%04x)" % base, path, ln)
                elif a8[nm] != base:
                    add("REG_", "A%sXX_%s" % (g, nm), "A8XX moved 0x%04x -> 0x%04x" % (base, a8[nm]), path, ln)
    for (kind, nm, why), locs in hits.items():
        print("%-8s %-44s %s" % (kind, nm, why))
        print("         " + ", ".join(locs[:12]) + (" ..." if len(locs) > 12 else ""))
    print("\n%d register name(s) need Gen8 handling" % len(hits))
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
