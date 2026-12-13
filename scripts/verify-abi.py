#!/usr/bin/env python3
"""
Verify that structs vendored in local HDA headers match the running kernel's
BTF layout (size and member offsets) before loading snd-hda-codec-cs8409.ko.

A field mismatch in vendored private kernel headers (e.g. struct hda_multi_out
or struct hda_jack_tbl) compiles cleanly without warnings but corrupts memory
at runtime. Comparing the module's embedded .BTF against /sys/kernel/btf/*
catches any layout drift before insmod.

Usage:
    python3 scripts/verify-abi.py [path/to/snd-hda-codec-cs8409.ko]

Exit codes:
    0  All shared struct layouts match the running kernel BTF
    1  Layout mismatch detected (DO NOT LOAD)
    2  Missing pahole, module .ko, or /sys/kernel/btf/*
"""

import os
import re
import shutil
import subprocess
import sys

STRUCTS = [
    ("hda_multi_out",  ["snd_hda_codec_generic", "snd_hda_codec"]),
    ("auto_pin_cfg",   ["snd_hda_codec_generic", "snd_hda_codec"]),
    ("hda_input_mux",  ["snd_hda_codec_generic", "snd_hda_codec"]),
    ("nid_path",       ["snd_hda_codec_generic"]),
    ("hda_gen_spec",   ["snd_hda_codec_generic"]),
    ("hda_jack_tbl",   ["snd_hda_codec"]),
    ("hda_cvt_setup",  ["snd_hda_codec"]),
]

BTF_BASE = "/sys/kernel/btf/vmlinux"


def query_struct(btf_path, struct_name):
    cmd = ["pahole", "--btf_base", BTF_BASE, "-C", struct_name, btf_path]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0 or not p.stdout.strip():
        return None
    size = None
    fields = []
    for line in p.stdout.splitlines():
        m_size = re.search(r"/\*\s*size:\s*(\d+),\s*cachelines:", line)
        if m_size:
            size = int(m_size.group(1))
            continue
        m_fld = re.match(r"^\s*[^/].*?\b([A-Za-z_]\w*)(?:\[[^\]]*\])?(?::\d+)?;\s*/\*\s*(\d+(?::\d+)?)\s+\d+\s*\*/", line)
        if m_fld:
            fields.append((m_fld.group(1), m_fld.group(2)))
    if size is None:
        return None
    return size, fields


def main():
    ko = sys.argv[1] if len(sys.argv) > 1 else "snd-hda-codec-cs8409.ko"
    if not shutil.which("pahole"):
        print("ERROR: pahole not found (install dwarves)", file=sys.stderr)
        return 2
    if not os.path.exists(BTF_BASE):
        print(f"ERROR: {BTF_BASE} not available (CONFIG_DEBUG_INFO_BTF disabled?)", file=sys.stderr)
        return 2
    if not os.path.exists(ko):
        print(f"ERROR: {ko} not found (run make first)", file=sys.stderr)
        return 2

    mismatches = 0
    checked = 0

    for name, mods in STRUCTS:
        mod_layout = query_struct(ko, name)
        if mod_layout is None:
            print(f"  SKIP  struct {name}: not present in {ko} BTF")
            continue

        kern_layout = None
        kern_src = None
        for m in mods:
            p = f"/sys/kernel/btf/{m}"
            if os.path.exists(p):
                kern_layout = query_struct(p, name)
                if kern_layout is not None:
                    kern_src = m
                    break

        if kern_layout is None:
            print(f"  SKIP  struct {name}: not present in kernel BTF ({', '.join(mods)})")
            continue

        checked += 1
        m_size, m_fields = mod_layout
        k_size, k_fields = kern_layout

        if m_size != k_size or m_fields != k_fields:
            mismatches += 1
            print(f"  FAIL  struct {name} (vs {kern_src}): module size={m_size}, kernel size={k_size}")
            m_map = dict(m_fields)
            k_map = dict(k_fields)
            for fname, foff in m_fields:
                if fname not in k_map:
                    print(f"          extra field in module: {fname} @ {foff}")
                elif k_map[fname] != foff:
                    print(f"          offset drift: {fname}: module={foff} vs kernel={k_map[fname]}")
            for fname, foff in k_fields:
                if fname not in m_map:
                    print(f"          missing field in module: {fname} @ {foff}")
        else:
            print(f"  OK    struct {name:<16} size={m_size:<5} ({len(m_fields)} fields match {kern_src})")

    if checked == 0:
        print("ERROR: no structs could be compared against kernel BTF", file=sys.stderr)
        return 2
    if mismatches:
        print(f"\nABI CHECK FAILED: {mismatches} struct mismatch(es) detected.", file=sys.stderr)
        return 1
    print(f"\nABI CHECK PASSED: {checked}/{checked} shared structs match running kernel BTF.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
