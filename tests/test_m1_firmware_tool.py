import hashlib
import io
import json
import os
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest


TOOL_PATH = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "tools",
    "extract_gsp_firmware.py",
)


def make_synth_gsp_elf(version_str: str, payload_bytes: bytes = b"\x5A" * 4096) -> bytes:
    shstrtab = b"\x00.shstrtab\x00.fwversion\x00.fwsignature_ga10x\x00.fwimage\x00"
    ver_bytes = version_str.encode("ascii") + b"\x00"
    sig_bytes = bytes((0xA5 ^ ((i * 7) & 0xFF)) for i in range(128))

    shstr_off = 64
    ver_off = (shstr_off + len(shstrtab) + 15) & ~15
    sig_off = (ver_off + len(ver_bytes) + 15) & ~15
    img_off = (sig_off + len(sig_bytes) + 15) & ~15
    shoff = (img_off + len(payload_bytes) + 15) & ~15

    total = shoff + 5 * 64
    buf = bytearray(total)

    buf[0:7] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<HHI", buf, 0x10, 2, 243, 1)
    struct.pack_into("<Q", buf, 0x28, shoff)
    struct.pack_into("<H", buf, 0x34, 64)
    struct.pack_into("<HHH", buf, 0x3A, 64, 5, 1)

    buf[shstr_off : shstr_off + len(shstrtab)] = shstrtab
    buf[ver_off : ver_off + len(ver_bytes)] = ver_bytes
    buf[sig_off : sig_off + len(sig_bytes)] = sig_bytes
    buf[img_off : img_off + len(payload_bytes)] = payload_bytes

    def write_shdr(idx: int, name_off: int, sh_type: int, off: int, size: int) -> None:
        base = shoff + idx * 64
        struct.pack_into("<II", buf, base, name_off, sh_type)
        struct.pack_into("<QQ", buf, base + 0x18, off, size)

    write_shdr(0, 0, 0, 0, 0)
    write_shdr(1, 1, 3, shstr_off, len(shstrtab))
    write_shdr(2, 11, 1, ver_off, len(ver_bytes))
    write_shdr(3, 22, 1, sig_off, len(sig_bytes))
    write_shdr(4, 41, 1, img_off, len(payload_bytes))
    return bytes(buf)


def create_tar_archive(path: str, files: dict[str, bytes]) -> None:
    with tarfile.open(path, "w:gz") as tf:
        for name, data in files.items():
            ti = tarfile.TarInfo(name=name)
            ti.size = len(data)
            tf.addfile(ti, io.BytesIO(data))


class TestExtractGspFirmwareTool(unittest.TestCase):
    def test_extracts_stages_and_writes_sha256_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fw_blob = make_synth_gsp_elf("570.144", b"\x33" * 8192)
            booter_blob = b"\x77" * 512
            archive = os.path.join(tmp, "nvidia-570.144.tar.gz")
            out_dir = os.path.join(tmp, "staged")
            expected_sha = hashlib.sha256(fw_blob).hexdigest()
            expected_boot_sha = hashlib.sha256(booter_blob).hexdigest()

            create_tar_archive(
                archive,
                {
                    "firmware/gsp_ga10x.bin": fw_blob,
                    "firmware/booter_unload_ga102.bin": booter_blob,
                },
            )

            proc = subprocess.run(
                [
                    sys.executable,
                    TOOL_PATH,
                    "--archive",
                    archive,
                    "--output-dir",
                    out_dir,
                    "--expected-sha256",
                    expected_sha,
                    "--branch",
                    "570",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)

            staged_fw = os.path.join(out_dir, "GSPGA10X.BIN")
            self.assertTrue(os.path.isfile(staged_fw))
            with open(staged_fw, "rb") as f:
                self.assertEqual(f.read(), fw_blob)

            manifest_path = os.path.join(out_dir, "gsp_manifest.json")
            self.assertTrue(os.path.isfile(manifest_path))
            with open(manifest_path, "r", encoding="utf-8") as f:
                manifest = json.load(f)

            self.assertEqual(manifest["branch"], 570)
            self.assertEqual(manifest["fw_version"], "570.144")
            self.assertEqual(manifest["files"]["GSPGA10X.BIN"]["sha256"], expected_sha)
            self.assertEqual(manifest["files"]["GSPGA10X.BIN"]["size"], len(fw_blob))
            self.assertEqual(
                manifest["files"]["BOOTUL.BIN"]["sha256"], expected_boot_sha
            )

    def test_rejects_checksum_mismatch_with_nonzero_exit(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fw_blob = make_synth_gsp_elf("570.144", b"\x44" * 4096)
            archive = os.path.join(tmp, "nvidia-570.144.tar.gz")
            out_dir = os.path.join(tmp, "staged")
            create_tar_archive(archive, {"nvidia/gsp_ga10x.bin": fw_blob})

            proc = subprocess.run(
                [
                    sys.executable,
                    TOOL_PATH,
                    "--archive",
                    archive,
                    "--output-dir",
                    out_dir,
                    "--expected-sha256",
                    "0" * 64,
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 2)
            self.assertIn("mismatch", proc.stderr.lower())
            self.assertFalse(os.path.exists(os.path.join(out_dir, "GSPGA10X.BIN")))

    def test_rejects_wrong_branch_535_firmware(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fw_blob = make_synth_gsp_elf("535.113.01", b"\x55" * 4096)
            archive = os.path.join(tmp, "nvidia-535.tar.gz")
            out_dir = os.path.join(tmp, "staged")
            create_tar_archive(archive, {"gsp_ga10x.bin": fw_blob})

            proc = subprocess.run(
                [
                    sys.executable,
                    TOOL_PATH,
                    "--archive",
                    archive,
                    "--output-dir",
                    out_dir,
                    "--branch",
                    "570",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 3)
            self.assertIn("branch mismatch", proc.stderr.lower())
            self.assertFalse(os.path.exists(os.path.join(out_dir, "GSPGA10X.BIN")))

    def test_rejects_missing_fwversion_section(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            # Build minimal ELF64 without .fwversion section.
            shstrtab = b"\x00.shstrtab\x00.fwsignature_ga10x\x00.fwimage\x00"
            sig_bytes = bytes((0xA5 ^ ((i * 7) & 0xFF)) for i in range(128))
            payload = b"\x66" * 4096
            shstr_off = 64
            sig_off = (shstr_off + len(shstrtab) + 15) & ~15
            img_off = (sig_off + len(sig_bytes) + 15) & ~15
            shoff = (img_off + len(payload) + 15) & ~15
            buf = bytearray(shoff + 4 * 64)
            buf[0:7] = b"\x7fELF\x02\x01\x01"
            struct.pack_into("<HHI", buf, 0x10, 2, 243, 1)
            struct.pack_into("<Q", buf, 0x28, shoff)
            struct.pack_into("<H", buf, 0x34, 64)
            struct.pack_into("<HHH", buf, 0x3A, 64, 4, 1)
            buf[shstr_off : shstr_off + len(shstrtab)] = shstrtab
            buf[sig_off : sig_off + len(sig_bytes)] = sig_bytes
            buf[img_off : img_off + len(payload)] = payload
            for idx, (noff, sht, off, sz) in enumerate([
                (0, 0, 0, 0),
                (1, 3, shstr_off, len(shstrtab)),
                (11, 1, sig_off, len(sig_bytes)),
                (30, 1, img_off, len(payload)),
            ]):
                base = shoff + idx * 64
                struct.pack_into("<II", buf, base, noff, sht)
                struct.pack_into("<QQ", buf, base + 0x18, off, sz)

            archive = os.path.join(tmp, "nvidia-nover.tar.gz")
            out_dir = os.path.join(tmp, "staged")
            create_tar_archive(archive, {"gsp_ga10x.bin": bytes(buf)})

            proc = subprocess.run(
                [
                    sys.executable,
                    TOOL_PATH,
                    "--archive",
                    archive,
                    "--output-dir",
                    out_dir,
                    "--branch",
                    "570",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 3)
            self.assertIn(".fwversion", proc.stderr.lower())
            self.assertFalse(os.path.exists(out_dir))


if __name__ == "__main__":
    unittest.main()
