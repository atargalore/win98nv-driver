# SPDX-License-Identifier: MIT
"""Release package integrity gate for dist/nv9x/ (Task 16)."""

import os
import re
import struct
import subprocess
import unittest


REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIST_DIR = os.path.join(REPO_ROOT, "dist", "nv9x")
INF_PATH = os.path.join(REPO_ROOT, "inf", "nv9x.inf")
OBJDUMP = "i686-w64-mingw32-objdump"
WDIS = "/home/antigravity/.local/opt/watcom/binl64/wdis"

EXPECTED_FILES = {
    "NV9X.VXD",
    "NV9X.DRV",
    "NVDD32.DLL",
    "NVGL9X.DLL",
    "SGL.DLL",
    "SGLHW.INI",
    "VBEAF.DRV",
    "GLIDE2X.OVL",
    "GLIDE2X.DLL",
    "GLIDE3X.DLL",
    "NV9X.CPL",
    "NV9X.INF",
    "INSTALL.BAT",
}

EXPECTED_CPL_EXPORTS = [
    "CPlApplet",
    "DllCanUnloadNow",
    "DllGetClassObject",
    "DllRegisterServer",
    "DllUnregisterServer",
    "Nv9xOpenControlPanel",
]

ALLOWED_CPL_IMPORTS = {
    "kernel32.dll",
    "user32.dll",
    "gdi32.dll",
    "advapi32.dll",
    "comctl32.dll",
    "msvcrt.dll",
}

CPL_CLSID = "{7D90C001-4E56-3958-9853-454746583031}"

X87_MNEMONIC_RE = re.compile(
    r"^\s*[0-9A-Fa-f]+\s+(?:[0-9A-Fa-f]{2}\s+)+\t+"
    r"(f(?:add|sub|mul|div|ld|st|xch|com|abs|chs|sqrt|sin|cos|tan|atan|"
    r"pat|rnd|scale|prem|yl2|2xm1|init|ninit|wait|save|nsave|rstor|env|"
    r"nenv|cw|sw|nop|dec|inc|free|cmov|ild|ist|bld|bst|ucom|xam|tst|"
    r"l2t|l2e|lg2|ln2|lpi|ldz|ld1))\w*\b",
    re.IGNORECASE,
)


def parse_def_exports(def_path: str) -> list[str]:
    names: list[str] = []
    in_exports = False
    with open(def_path, "r", encoding="utf-8") as fh:
        for raw in fh:
            line = raw.split(";", 1)[0].strip()
            if not line:
                continue
            if line.upper() == "EXPORTS":
                in_exports = True
                continue
            if in_exports:
                names.append(line.split()[0].split("=")[0])
    return names


def parse_pe_info(path: str) -> dict:
    with open(path, "rb") as fh:
        data = fh.read()
    if data[:2] != b"MZ":
        raise AssertionError(f"{path}: missing MZ header")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise AssertionError(f"{path}: missing PE signature")
    machine, num_secs = struct.unpack_from("<HH", data, pe_off + 4)
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    opt_magic = struct.unpack_from("<H", data, opt_off)[0]
    image_base = struct.unpack_from("<I", data, opt_off + 28)[0]
    dll_characteristics = struct.unpack_from("<H", data, opt_off + 70)[0]
    sec_off = opt_off + opt_size
    sections = []
    for i in range(num_secs):
        s = sec_off + i * 40
        sec_name = data[s : s + 8].rstrip(b"\x00").decode("ascii", errors="ignore")
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, s + 8)
        chars = struct.unpack_from("<I", data, s + 36)[0]
        sections.append((sec_name, vsize, vaddr, rsize, rptr, chars))

    def rva_to_off(rva: int) -> int:
        for _, vsize, vaddr, rsize, rptr, _ in sections:
            span = max(vsize, rsize)
            if vaddr <= rva < vaddr + span:
                return rptr + (rva - vaddr)
        raise AssertionError(f"{path}: RVA {hex(rva)} not mapped")

    def read_cstr(off: int) -> str:
        end = data.index(b"\x00", off)
        return data[off:end].decode("ascii", errors="strict")

    exports: list[tuple[int, str]] = []
    exp_rva, exp_sz = struct.unpack_from("<II", data, opt_off + 96)
    if exp_rva and exp_sz:
        eo = rva_to_off(exp_rva)
        ord_base = struct.unpack_from("<I", data, eo + 16)[0]
        num_names = struct.unpack_from("<I", data, eo + 24)[0]
        names_rva = struct.unpack_from("<I", data, eo + 32)[0]
        ords_rva = struct.unpack_from("<I", data, eo + 36)[0]
        names_off = rva_to_off(names_rva)
        ords_off = rva_to_off(ords_rva)
        for i in range(num_names):
            nrva = struct.unpack_from("<I", data, names_off + i * 4)[0]
            ord_idx = struct.unpack_from("<H", data, ords_off + i * 2)[0]
            exports.append((ord_base + ord_idx, read_cstr(rva_to_off(nrva))))

    imports: list[str] = []
    imp_rva, imp_sz = struct.unpack_from("<II", data, opt_off + 104)
    if imp_rva and imp_sz:
        io = rva_to_off(imp_rva)
        while io + 20 <= len(data):
            name_rva = struct.unpack_from("<I", data, io + 12)[0]
            if name_rva == 0:
                break
            imports.append(read_cstr(rva_to_off(name_rva)))
            io += 20

    res_rva, res_sz = struct.unpack_from("<II", data, opt_off + 112)
    res_types: set[int] = set()
    if res_rva and res_sz:
        ro = rva_to_off(res_rva)
        n_named, n_id = struct.unpack_from("<HH", data, ro + 12)
        for i in range(n_named + n_id):
            entry_id = struct.unpack_from("<I", data, ro + 16 + i * 8)[0]
            if (entry_id & 0x80000000) == 0:
                res_types.add(entry_id)

    return {
        "machine": machine,
        "opt_magic": opt_magic,
        "image_base": image_base,
        "dll_characteristics": dll_characteristics,
        "sections": sections,
        "exports": exports,
        "imports": imports,
        "res_types": res_types,
    }


class TestPackageIntegrity(unittest.TestCase):
    def test_inf_references_and_all_13_dist_files_exist(self) -> None:
        with open(INF_PATH, "r", encoding="utf-8") as fh:
            inf_text = fh.read()

        source_files: set[str] = set()
        in_sdf = False
        for raw in inf_text.splitlines():
            line = raw.split(";", 1)[0].strip()
            if not line:
                continue
            if line.startswith("[") and line.endswith("]"):
                in_sdf = line.lower() == "[sourcedisksfiles]"
                continue
            if in_sdf and "=" in line:
                source_files.add(line.split("=", 1)[0].strip().upper())

        self.assertEqual(source_files, EXPECTED_FILES)
        for fname in sorted(EXPECTED_FILES):
            full = os.path.join(DIST_DIR, fname)
            self.assertTrue(os.path.isfile(full), f"Missing release artifact: {full}")
            self.assertGreater(os.path.getsize(full), 0, f"Empty artifact: {full}")

    def test_inf_registers_cpl_under_both_shellex_keys(self) -> None:
        with open(INF_PATH, "r", encoding="utf-8") as fh:
            inf_text = fh.read()

        self.assertIn(
            f'HKCR,"CLSID\\{CPL_CLSID}\\InProcServer32",,,"%11%\\nv9x.cpl"',
            inf_text,
        )
        self.assertIn(
            f'HKR,"shellex\\PropertySheetHandlers\\NV9XPanels",,,"{CPL_CLSID}"',
            inf_text,
        )
        self.assertIn(
            f'HKLM,"Software\\Microsoft\\Windows\\CurrentVersion\\Controls Folder\\Display\\shellex\\PropertySheetHandlers\\NV9XPanels",,,"{CPL_CLSID}"',
            inf_text,
        )

    def test_inf_pci_ids_match_nv9x_config_table(self) -> None:
        config_path = os.path.join(REPO_ROOT, "src", "common", "nv9x_config.c")
        with open(INF_PATH, "r", encoding="utf-8") as fh:
            inf_text = fh.read()
        with open(config_path, "r", encoding="utf-8") as fh:
            cfg_text = fh.read()

        model_ids: list[str] = []
        model_tokens: list[str] = []
        string_tokens: set[str] = set()
        section = ""
        model_re = re.compile(
            r"^%([A-Za-z0-9_]+)%\s*=\s*NV9X_Install,PCI\\VEN_10DE&DEV_([0-9A-Fa-f]{4})$"
        )
        for raw in inf_text.splitlines():
            line = raw.split(";", 1)[0].strip()
            if not line:
                continue
            if line.startswith("[") and line.endswith("]"):
                section = line[1:-1].strip().lower()
                continue
            if section == "nv9x_models":
                m = model_re.match(line)
                self.assertIsNotNone(m, f"Unexpected [NV9X_Models] line: {line}")
                assert m is not None
                model_tokens.append(m.group(1))
                model_ids.append(m.group(2).upper())
            elif section == "strings" and "=" in line:
                string_tokens.add(line.split("=", 1)[0].strip())

        self.assertEqual(len(model_ids), len(set(model_ids)), "Duplicate PCI IDs in inf/nv9x.inf")
        missing_strings = sorted(set(model_tokens) - string_tokens)
        self.assertEqual(missing_strings, [], f"Missing [Strings] definitions: {missing_strings}")

        cfg_ids = [
            dev.upper()
            for dev in re.findall(r"NV9X_(?:GA10X|AD10X)_ENTRY\(\s*0x([0-9A-Fa-f]{4})u", cfg_text)
        ]
        self.assertEqual(len(cfg_ids), len(set(cfg_ids)), "Duplicate PCI IDs in nv9x_config.c")
        self.assertEqual(len(cfg_ids), 85, f"Expected 85 PCI IDs in nv9x_config.c, got {len(cfg_ids)}")
        self.assertEqual(
            set(model_ids),
            set(cfg_ids),
            f"INF vs nv9x_config.c drift: only_inf={sorted(set(model_ids) - set(cfg_ids))} "
            f"only_cfg={sorted(set(cfg_ids) - set(model_ids))}",
        )

    def test_non_pe_binary_signatures(self) -> None:
        with open(os.path.join(DIST_DIR, "NV9X.VXD"), "rb") as fh:
            vxd = fh.read()
        self.assertEqual(vxd[:2], b"MZ")
        le_off = struct.unpack_from("<I", vxd, 0x3C)[0]
        self.assertEqual(vxd[le_off : le_off + 2], b"LE")
        self.assertIn(struct.pack("<H", 0x7D90), vxd)
        self.assertIn(b"NV9X    ", vxd)

        with open(os.path.join(DIST_DIR, "NV9X.DRV"), "rb") as fh:
            drv = fh.read()
        self.assertEqual(drv[:2], b"MZ")
        ne_off = struct.unpack_from("<I", drv, 0x3C)[0]
        self.assertEqual(drv[ne_off : ne_off + 2], b"NE")

        with open(os.path.join(DIST_DIR, "GLIDE2X.OVL"), "rb") as fh:
            ovl = fh.read()
        self.assertEqual(ovl[:2], b"MZ")
        ovl_off = struct.unpack_from("<I", ovl, 0x3C)[0]
        self.assertEqual(ovl[ovl_off : ovl_off + 2], b"LE")

        with open(os.path.join(DIST_DIR, "VBEAF.DRV"), "rb") as fh:
            vbeaf = fh.read()
        self.assertTrue(vbeaf.startswith(b"VBEAF.DRV\x00"))
        ver = struct.unpack_from("<I", vbeaf, 12)[0]
        self.assertEqual(ver, 0x00000200)
        self.assertEqual(sum(struct.unpack_from("<80I", vbeaf, 0)) & 0xFFFFFFFF, 0)

        with open(os.path.join(DIST_DIR, "SGLHW.INI"), "r", encoding="ascii") as fh:
            ini = fh.read()
        self.assertIn("[Default]", ini)
        self.assertIn("SW_XRegionSize=32", ini)
        self.assertIn("SW_YRegionSize=32", ini)

        for src_rel, dst_name in [("inf/nv9x.inf", "NV9X.INF"), ("inf/install.bat", "INSTALL.BAT")]:
            with open(os.path.join(REPO_ROOT, src_rel), "rb") as f1, open(
                os.path.join(DIST_DIR, dst_name), "rb"
            ) as f2:
                self.assertEqual(f1.read(), f2.read())

    def test_pe_dll_and_cpl_exports_imports_and_flags(self) -> None:
        # NVDD32.DLL: ImageBase 0xB0000000, DYNAMIC_BASE cleared, .text/.nvshrd SHARED,
        # CRT .data/.bss unshared, zero .debug_* sections, zero WineD3D imports.
        nvdd = parse_pe_info(os.path.join(DIST_DIR, "NVDD32.DLL"))
        self.assertEqual(nvdd["machine"], 0x014C)
        self.assertEqual(nvdd["opt_magic"], 0x010B)
        self.assertEqual(nvdd["image_base"], 0xB0000000)
        self.assertEqual(
            nvdd["dll_characteristics"] & 0x0040,
            0,
            "NVDD32.DLL must have DYNAMIC_BASE cleared",
        )
        sec_map = {name: chars for name, *_, chars in nvdd["sections"]}
        self.assertIn(".text", sec_map)
        self.assertIn(".nvshrd", sec_map)
        self.assertIn(".data", sec_map)
        self.assertIn(".bss", sec_map)
        self.assertNotEqual(sec_map[".text"] & 0x10000000, 0, ".text must be SHARED")
        self.assertNotEqual(sec_map[".nvshrd"] & 0x10000000, 0, ".nvshrd must be SHARED")
        self.assertEqual(sec_map[".data"] & 0x10000000, 0, ".data must NOT be SHARED")
        self.assertEqual(sec_map[".bss"] & 0x10000000, 0, ".bss must NOT be SHARED")
        debug_secs = [name for name in sec_map if name.startswith(".debug")]
        self.assertEqual(debug_secs, [], f"NVDD32.DLL contains unstripped debug sections: {debug_secs}")
        for imp in nvdd["imports"]:
            self.assertNotIn("wined3d", imp.lower())

        # SGL.DLL: 142 alphabetical Matrox m3D 4.1.1.5 exports.
        sgl = parse_pe_info(os.path.join(DIST_DIR, "SGL.DLL"))
        self.assertEqual(sgl["machine"], 0x014C)
        expected_sgl = parse_def_exports(os.path.join(REPO_ROOT, "src", "pvr", "sgl_exports.def"))
        self.assertEqual(len(expected_sgl), 142)
        self.assertEqual(expected_sgl, sorted(expected_sgl))
        sgl_names = [name for _, name in sgl["exports"]]
        self.assertEqual(len(sgl_names), 142)
        self.assertEqual(sgl_names, expected_sgl)

        # NVGL9X.DLL: exact 12 Drv* exports.
        gl = parse_pe_info(os.path.join(DIST_DIR, "NVGL9X.DLL"))
        self.assertEqual(gl["machine"], 0x014C)
        expected_gl = sorted(parse_def_exports(os.path.join(REPO_ROOT, "src", "gl", "nvgl9x.def")))
        self.assertEqual(len(expected_gl), 12)
        self.assertEqual(sorted(name for _, name in gl["exports"]), expected_gl)

        # Glide PE DLLs.
        for name in ("GLIDE2X.DLL", "GLIDE3X.DLL"):
            info = parse_pe_info(os.path.join(DIST_DIR, name))
            self.assertEqual(info["machine"], 0x014C)

        # NV9X.CPL: exact 6 undecorated exports, stock Win98 DLL imports only, icon + dialog resources.
        cpl_path = os.path.join(DIST_DIR, "NV9X.CPL")
        cpl = parse_pe_info(cpl_path)
        self.assertEqual(cpl["machine"], 0x014C)
        self.assertEqual(cpl["opt_magic"], 0x010B)
        cpl_names = sorted(name for _, name in cpl["exports"])
        self.assertEqual(cpl_names, EXPECTED_CPL_EXPORTS)
        for imp in cpl["imports"]:
            low = imp.lower()
            self.assertIn(low, ALLOWED_CPL_IMPORTS, f"Unexpected NV9X.CPL import: {imp}")
            for banned in ("wined3d", "mfc", "atl", "libgcc", "ole32"):
                self.assertNotIn(banned, low)
        # RT_ICON=3, RT_DIALOG=5, RT_GROUP_ICON=14, RT_STRING=6
        self.assertTrue({3, 5, 14}.issubset(cpl["res_types"]), f"Missing resources: {cpl['res_types']}")

        # Double-check via objdump output so undecorated exports are verified independently.
        proc = subprocess.run(
            [OBJDUMP, "-p", cpl_path],
            capture_output=True,
            text=True,
            check=True,
        )
        for exp in EXPECTED_CPL_EXPORTS:
            self.assertRegex(
                proc.stdout,
                re.compile(rf"\[\s*\d+\]\s+{re.escape(exp)}\s*$", re.MULTILINE),
                f"Missing undecorated export {exp}",
            )

    def test_no_proprietary_bin_blobs_in_repo_or_dist(self) -> None:
        proc = subprocess.run(
            ["git", "ls-files"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=True,
        )
        tracked_bins = [
            line for line in proc.stdout.splitlines() if line.lower().endswith(".bin")
        ]
        self.assertEqual(tracked_bins, [], f"Tracked .bin files found: {tracked_bins}")

        dist_bins = [
            f for f in os.listdir(DIST_DIR) if f.lower().endswith(".bin")
        ]
        self.assertEqual(dist_bins, [], f"Firmware .bin files in dist/nv9x/: {dist_bins}")

    def test_zero_ring0_x87_fp_in_nv9x_vxd(self) -> None:
        ow_dir = os.path.join(REPO_ROOT, "build", "ow")
        map_path = os.path.join(ow_dir, "nv9x_vxd.map")
        self.assertTrue(os.path.isfile(map_path), f"Missing {map_path}")
        with open(map_path, "r", encoding="utf-8", errors="ignore") as fh:
            map_text = fh.read()
        for sym in ("__CHP", "__FLT", "__DBL", "__8087", "fpu"):
            self.assertNotIn(sym.lower(), map_text.lower(), f"Forbidden FP symbol {sym} in nv9x_vxd.map")

        vxd_objs = [
            "nv9x_config.obj",
            "pci_bar_pat.obj",
            "vram_vmm.obj",
            "gsp_radix3.obj",
            "gsp_boot_rpc.obj",
            "nvdisplay.obj",
            "dos_3d_blit.obj",
            "minivdd_vga.obj",
            "vbe30.obj",
            "vxd_main.obj",
            "vxd_entry.obj",
            "vbe_pm16.obj",
        ]
        self.assertTrue(os.path.isfile(WDIS), f"Missing Open Watcom disassembler: {WDIS}")
        hits: list[str] = []
        for obj_name in vxd_objs:
            obj_path = os.path.join(ow_dir, obj_name)
            self.assertTrue(os.path.isfile(obj_path), f"Missing {obj_path}")
            proc = subprocess.run(
                [WDIS, "-s", obj_path],
                capture_output=True,
                text=True,
                check=True,
            )
            for line in proc.stdout.splitlines():
                if X87_MNEMONIC_RE.match(line):
                    hits.append(f"{obj_name}: {line.strip()}")
        self.assertEqual(hits, [], f"Ring-0 x87 instructions found:\n" + "\n".join(hits))


if __name__ == "__main__":
    unittest.main()
