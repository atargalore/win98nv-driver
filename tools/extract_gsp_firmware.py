#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Deterministic SHA-256-verified extractor for NVIDIA r570 GSP firmware blobs."""

import argparse
import hashlib
import json
import os
import struct
import sys
import tarfile
import zipfile
from typing import Dict, Optional, Tuple


# Map lowercase source basenames (or normalized aliases) to DOS 8.3 staged names.
BOOTER_MAP: Dict[str, str] = {
    "booter_load_ga102.bin": "BOOTLD.BIN",
    "booter_unload_ga102.bin": "BOOTUL.BIN",
    "booter_load_ad102.bin": "BOOTLDA.BIN",
    "booter_unload_ad102.bin": "BOOTULA.BIN",
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_elf_fwversion(data: bytes) -> Optional[str]:
    if len(data) < 64 or data[0:6] != b"\x7fELF\x02\x01":
        return None
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    if (
        shentsize < 64
        or shnum == 0
        or shnum > 128
        or shstrndx >= shnum
        or shoff == 0
        or shoff + shnum * shentsize > len(data)
    ):
        return None

    shstr_hdr = shoff + shstrndx * shentsize
    shstr_off, shstr_sz = struct.unpack_from("<QQ", data, shstr_hdr + 0x18)
    if shstr_off + shstr_sz > len(data) or shstr_sz == 0:
        return None
    shstr = data[shstr_off : shstr_off + shstr_sz]

    for i in range(shnum):
        hdr = shoff + i * shentsize
        name_off = struct.unpack_from("<I", data, hdr)[0]
        off, sz = struct.unpack_from("<QQ", data, hdr + 0x18)
        if name_off >= len(shstr):
            continue
        end = shstr.find(b"\x00", name_off)
        name = shstr[name_off : end if end != -1 else len(shstr)]
        if name == b".fwversion" and sz > 0 and off + sz <= len(data):
            raw = data[off : off + sz].split(b"\x00", 1)[0]
            return raw.decode("ascii", errors="ignore").strip()
    return None


def parse_major(version_str: str) -> Optional[int]:
    head = version_str.split(".", 1)[0]
    if head.isdigit():
        return int(head, 10)
    return None


def match_firmware_name(member_name: str, expected_branch: int) -> Optional[str]:
    del expected_branch
    norm = member_name.replace("\\", "/").lower()
    base = os.path.basename(norm)
    if base == "gsp_ga10x.bin":
        return "GSPGA10X.BIN"
    if base.startswith("gsp-") and base.endswith(".bin"):
        # Accept linux-firmware naming for Ampere GA10x / Ada AD10x only.
        if any(tag in norm for tag in ("ga102/gsp/", "ga10x/gsp/", "ad102/gsp/", "ad10x/gsp/")):
            return "GSPGA10X.BIN"
    if base in BOOTER_MAP:
        return BOOTER_MAP[base]
    return None


def read_archive_entries(archive_path: str, expected_branch: int) -> Dict[str, Tuple[str, bytes]]:
    found: Dict[str, Tuple[str, bytes]] = {}
    lower = archive_path.lower()

    if os.path.isdir(archive_path):
        for root, _, filenames in os.walk(archive_path):
            for fname in sorted(filenames):
                full = os.path.join(root, fname)
                rel = os.path.relpath(full, archive_path)
                target = match_firmware_name(rel, expected_branch)
                if target and target not in found:
                    with open(full, "rb") as f:
                        found[target] = (rel, f.read())
        return found

    if lower.endswith(".zip"):
        with zipfile.ZipFile(archive_path, "r") as zf:
            for info in zf.infolist():
                if info.is_dir():
                    continue
                target = match_firmware_name(info.filename, expected_branch)
                if target and target not in found:
                    found[target] = (info.filename, zf.read(info))
        return found

    with tarfile.open(archive_path, "r:*") as tf:
        for member in tf.getmembers():
            if not member.isfile():
                continue
            target = match_firmware_name(member.name, expected_branch)
            if target and target not in found:
                fobj = tf.extractfile(member)
                if fobj is None:
                    continue
                found[target] = (member.name, fobj.read())
    return found


def load_expected_hashes(
    expected_sha256: Optional[str], expected_manifest: Optional[str]
) -> Dict[str, str]:
    expected: Dict[str, str] = {}
    if expected_manifest:
        with open(expected_manifest, "r", encoding="utf-8") as f:
            raw = json.load(f)
        files = raw.get("files", raw)
        for name, entry in files.items():
            if isinstance(entry, dict) and "sha256" in entry:
                expected[name.upper()] = entry["sha256"].strip().lower()
            elif isinstance(entry, str):
                expected[name.upper()] = entry.strip().lower()
    if expected_sha256:
        expected["GSPGA10X.BIN"] = expected_sha256.strip().lower()
    return expected


def main(argv: Optional[list] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Extract and SHA-256-verify NVIDIA r570 GSP firmware blobs for NV9X."
    )
    parser.add_argument("--archive", required=True, help="Source tar/zip archive or directory")
    parser.add_argument("--output-dir", required=True, help="Directory to stage GSPGA10X.BIN")
    parser.add_argument("--expected-sha256", help="Expected SHA-256 hex digest for GSPGA10X.BIN")
    parser.add_argument("--expected-manifest", help="Optional JSON manifest mapping filenames to sha256")
    parser.add_argument("--manifest-out", help="Output JSON manifest path (default: <output-dir>/gsp_manifest.json)")
    parser.add_argument("--branch", type=int, default=570, help="Expected GSP branch major (default: 570)")
    args = parser.parse_args(argv)

    if not os.path.exists(args.archive):
        print(f"error: archive not found: {args.archive}", file=sys.stderr)
        return 1

    try:
        entries = read_archive_entries(args.archive, args.branch)
    except (tarfile.TarError, zipfile.BadZipFile, OSError) as exc:
        print(f"error: failed to read archive: {exc}", file=sys.stderr)
        return 1

    if "GSPGA10X.BIN" not in entries:
        print("error: archive does not contain gsp_ga10x.bin", file=sys.stderr)
        return 1

    try:
        expected_hashes = load_expected_hashes(args.expected_sha256, args.expected_manifest)
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"error: failed to load expected manifest: {exc}", file=sys.stderr)
        return 1

    fw_source, fw_data = entries["GSPGA10X.BIN"]
    fw_version = parse_elf_fwversion(fw_data)
    if fw_version is None:
        print(
            f"error: missing or unparseable .fwversion section in {fw_source}",
            file=sys.stderr,
        )
        return 3
    major = parse_major(fw_version)
    if major is None or major != args.branch:
        print(
            f"error: firmware branch mismatch in {fw_source}: "
            f"got {fw_version}, expected branch {args.branch}",
            file=sys.stderr,
        )
        return 3

    manifest_files: Dict[str, Dict[str, object]] = {}
    for target_name in sorted(entries.keys()):
        source_name, data = entries[target_name]
        digest = sha256_bytes(data)
        exp = expected_hashes.get(target_name.upper())
        if exp is not None and digest != exp:
            print(
                f"error: SHA-256 mismatch for {target_name}: "
                f"got {digest}, expected {exp}",
                file=sys.stderr,
            )
            return 2
        manifest_files[target_name] = {
            "sha256": digest,
            "size": len(data),
            "source_name": source_name.replace("\\", "/"),
        }

    os.makedirs(args.output_dir, exist_ok=True)
    for target_name in sorted(entries.keys()):
        _, data = entries[target_name]
        out_path = os.path.join(args.output_dir, target_name)
        with open(out_path, "wb") as f:
            f.write(data)

    manifest = {
        "branch": args.branch,
        "files": manifest_files,
        "fw_version": fw_version if fw_version is not None else "",
        "schema": 1,
    }
    manifest_path = (
        args.manifest_out
        if args.manifest_out
        else os.path.join(args.output_dir, "gsp_manifest.json")
    )
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, sort_keys=True)
        f.write("\n")

    return 0


if __name__ == "__main__":
    sys.exit(main())
