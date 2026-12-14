#!/usr/bin/env python3
"""
Verify that structs vendored in local HDA headers match the target kernel's
BTF layout (size and member offsets) before loading or installing
snd-hda-codec-cs8409.ko.

A field mismatch in vendored private kernel headers (e.g. struct hda_multi_out
or struct hda_jack_tbl) compiles cleanly without warnings but corrupts memory
at runtime. Comparing the module's embedded .BTF against /sys/kernel/btf/*
or the target kernel's /lib/modules/<kver>/ binaries catches layout drift
before insmod or DKMS install.

Usage:
    python3 scripts/verify-abi.py [--kver KVER] [--allow-missing-btf]
                                  [--from-modules] [path/to/snd-hda-codec-cs8409.ko]

Exit codes:
    0  All shared struct layouts match target kernel BTF
       (or BTF/pahole unavailable when --allow-missing-btf is set)
    1  Layout mismatch detected (DO NOT LOAD / DO NOT INSTALL)
    2  Missing pahole, module .ko, or target kernel BTF
"""

import argparse
import gzip
import lzma
import os
import re
import shutil
import subprocess
import sys
import tempfile

STRUCTS = [
    ("hda_multi_out",  ["snd_hda_codec_generic", "snd_hda_codec"]),
    ("auto_pin_cfg",   ["snd_hda_codec_generic", "snd_hda_codec"]),
    ("hda_input_mux",  ["snd_hda_codec_generic", "snd_hda_codec"]),
    ("nid_path",       ["snd_hda_codec_generic"]),
    ("hda_gen_spec",   ["snd_hda_codec_generic"]),
    ("hda_jack_tbl",   ["snd_hda_codec"]),
]


def query_struct(btf_base, btf_path, struct_name):
    cmd = ["pahole", "--btf_base", btf_base, "-C", struct_name, btf_path]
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
        m_fld = re.match(
            r"^\s*[^/].*?\b([A-Za-z_]\w*)(?:\[[^\]]*\])?(?::\d+)?;\s*/\*\s*(\d+(?::\d+)?)\s+\d+\s*\*/",
            line,
        )
        if m_fld:
            fields.append((m_fld.group(1), m_fld.group(2)))
    if size is None:
        return None
    return size, fields


def resolve_btf_base(kver, use_sysfs):
    if use_sysfs and os.path.exists("/sys/kernel/btf/vmlinux"):
        return "/sys/kernel/btf/vmlinux"
    build_vmlinux = f"/lib/modules/{kver}/build/vmlinux"
    if os.path.exists(build_vmlinux):
        return build_vmlinux
    return None


def find_module_file(sound_dir, mod_name):
    if not os.path.isdir(sound_dir):
        return None
    variants = {mod_name, mod_name.replace("_", "-")}
    candidates = []
    for base in variants:
        for ext in (".ko", ".ko.xz", ".ko.gz", ".ko.zst"):
            candidates.append(base + ext)
    for root, _, files in os.walk(sound_dir):
        fset = set(files)
        for cand in candidates:
            if cand in fset:
                return os.path.join(root, cand)
    return None


def prepare_module_btf_path(mod_file, tmp_dir, cache):
    if mod_file in cache:
        return cache[mod_file]

    if mod_file.endswith(".ko"):
        cache[mod_file] = mod_file
        return mod_file

    out_path = os.path.join(tmp_dir, os.path.basename(mod_file).rsplit(".", 1)[0])
    if not out_path.endswith(".ko"):
        out_path += ".ko"

    try:
        if mod_file.endswith(".ko.xz"):
            with lzma.open(mod_file, "rb") as src, open(out_path, "wb") as dst:
                shutil.copyfileobj(src, dst)
        elif mod_file.endswith(".ko.gz"):
            with gzip.open(mod_file, "rb") as src, open(out_path, "wb") as dst:
                shutil.copyfileobj(src, dst)
        elif mod_file.endswith(".ko.zst"):
            if not shutil.which("zstd"):
                cache[mod_file] = None
                return None
            with open(out_path, "wb") as dst:
                p = subprocess.run(["zstd", "-dc", mod_file], stdout=dst, stderr=subprocess.PIPE)
                if p.returncode != 0:
                    cache[mod_file] = None
                    return None
        else:
            cache[mod_file] = None
            return None
    except OSError:
        cache[mod_file] = None
        return None

    cache[mod_file] = out_path
    return out_path


def missing_btf(msg, allow_missing):
    prefix = "WARNING" if allow_missing else "ERROR"
    print(f"{prefix}: {msg}", file=sys.stderr)
    return 0 if allow_missing else 2


def main():
    parser = argparse.ArgumentParser(description="Verify HDA struct ABI layouts against target kernel BTF.")
    parser.add_argument("ko", nargs="?", default="snd-hda-codec-cs8409.ko", help="Path to built module .ko")
    parser.add_argument("--kver", default=None, help="Target kernel version (defaults to running kernel)")
    parser.add_argument(
        "--allow-missing-btf",
        action="store_true",
        help="Exit 0 with warning when pahole or kernel BTF is unavailable (mismatches still fail with 1)",
    )
    parser.add_argument(
        "--from-modules",
        action="store_true",
        help="Read kernel BTF from /lib/modules/<kver>/ instead of /sys/kernel/btf/*",
    )
    args = parser.parse_args()

    kver = args.kver or os.uname().release
    use_sysfs = (kver == os.uname().release) and not args.from_modules

    if not os.path.exists(args.ko):
        print(f"ERROR: {args.ko} not found (run make first)", file=sys.stderr)
        return 2
    if not shutil.which("pahole"):
        return missing_btf("pahole not found (install dwarves); skipping ABI check", args.allow_missing_btf)

    btf_base = resolve_btf_base(kver, use_sysfs)
    if not btf_base:
        return missing_btf(
            f"vmlinux BTF unavailable for kernel {kver}; skipping ABI check",
            args.allow_missing_btf,
        )

    sound_dir = f"/lib/modules/{kver}/kernel/sound"
    mod_cache = {}
    mismatches = 0
    checked = 0

    with tempfile.TemporaryDirectory(prefix="cs8409-abi-") as tmp_dir:
        for name, mods in STRUCTS:
            mod_layout = query_struct(btf_base, args.ko, name)
            if mod_layout is None:
                print(f"  SKIP  struct {name}: not present in {args.ko} BTF")
                continue

            kern_layout = None
            kern_src = None
            for m in mods:
                sysfs_p = f"/sys/kernel/btf/{m}"
                if use_sysfs and os.path.exists(sysfs_p):
                    kern_layout = query_struct(btf_base, sysfs_p, name)
                    if kern_layout is not None:
                        kern_src = f"{m} ({kver})"
                        break
                else:
                    mod_file = find_module_file(sound_dir, m)
                    if mod_file:
                        btf_path = prepare_module_btf_path(mod_file, tmp_dir, mod_cache)
                        if btf_path:
                            kern_layout = query_struct(btf_base, btf_path, name)
                            if kern_layout is not None:
                                kern_src = f"{os.path.basename(mod_file)} ({kver})"
                                break

            if kern_layout is None:
                print(f"  SKIP  struct {name}: not present in kernel {kver} BTF ({', '.join(mods)})")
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

    if mismatches:
        print(f"\nABI CHECK FAILED: {mismatches} struct mismatch(es) detected for kernel {kver}.", file=sys.stderr)
        return 1
    if checked == 0:
        return missing_btf(
            f"no structs could be compared against kernel {kver} BTF",
            args.allow_missing_btf,
        )
    print(f"\nABI CHECK PASSED: {checked}/{checked} shared structs match kernel {kver} BTF.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
