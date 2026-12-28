# NV9X v1.0.0.1 — Windows 98 SE Graphics Driver Stack

MIT-licensed Windows 98 SE (`4.10.2222A`) graphics driver stack targeting **Desktop NVIDIA GeForce RTX 3080 (`GA102`)** and **RTX 40-series (`AD102`–`AD107`, including SUPER SKUs)** — built from commit `f1f3336` (`DriverVer=12/26/2026,1.0.0.1`).

> **Important:** This release is **offline-verified** (cross-built with Open Watcom v2, NASM, and MinGW-w64 i686; `16/16` CTest + `10/10` Python unittest suites passed). No physical Windows 98 SE + RTX hardware test pass has been run yet — see `HARDWARE_TEST_MATRIX.md` inside the archive for remaining bare-metal bring-up items.

## Supported GPUs (`VEN_10DE`, 22 PCI IDs)
- **Ampere `GA102` (7):** `2203`, `2204`, `2206`, `2207`, `2208`, `220A`, `2216`
- **Ada Lovelace `AD102` (3):** `2684`, `2685`, `2689`
- **Ada Lovelace `AD103` (4):** `2702`, `2704`, `2705`, `2709`
- **Ada Lovelace `AD104` (4):** `2782`, `2783`, `2786`, `2788`
- **Ada Lovelace `AD106` / `AD107` (4):** `2803`, `2805`, `2808`, `2882`

## Included Release Package (`nv9x-win98se-v1.0.0.1.zip`)
Standard Deflate ZIP archive compatible with classic Windows 98 archive tools:
- **13 driver & installer files (`nv9x/`):**
  - `NV9X.VXD` — 32-bit LE Ring-0 VxD (`0x7D90`), `r570` GSP-RM loader, `BAR1`/High-VRAM allocator, `NVDisplay`, `WarmDosUnload`, MiniVDD VGA/Mode-X & synthetic VBE 1.2/2.0/3.0 (`4F00h–4F0Bh`)
  - `NV9X.DRV` — 16-bit NE GDI display driver (`DIBENG` fallback + `0x902D` blits)
  - `VBEAF.DRV` — DOS VBE/AF 2.0 hardware-accelerated 2D driver (`0x902D`/`0xC7B5`)
  - `NVDD32.DLL` — Shared-arena (`0xB0000000`, `.text`/`.nvshrd` isolated from CRT `.data`/`.bss`) native DirectDraw 1–7 & Direct3D 3–8.1 HAL w/ Hardware T&L and portable `SM86`/`SM89` compiler (zero WineD3D shims)
  - `GLIDE2X.DLL`, `GLIDE3X.DLL`, `GLIDE2X.OVL` — Dual-TMU Voodoo2 (`SST-2`) Win98 Glide 2.x (with selective `S12.4` snap-bias stripping & pixel-center fix), Glide 3.0, and DOS DPMI Glide 2.x
  - `SGL.DLL`, `SGLHW.INI` — PowerVR Series 1 (`PCX1`/`PCX2`) driver exporting 142 alphabetical Matrox m3D `4.1.1.5` ordinals (`@1 ConvertBMPtoSGL` .. `@142 sgltri_triangles`) + `32x32` default `SGLHW.INI`
  - `NVGL9X.DLL` — Standalone OpenGL 1.5/2.1 WGL ICD (`12` `Drv*` exports) & 4 KB extension-string limiter (link with Mesa `24.3.x` `stw_icd.c` via `scripts/build_mesa_nvc0.sh` for full GL dispatch)
  - `NV9X.CPL` — Unified Control Panel applet (`"NV9X Graphics"`) & Display Properties (`desk.cpl`) shell extension injecting 6 tabs: **`NV9X`**, **`Direct3D`**, **`OpenGL`**, **`3dfx`**, **`PowerVR`**, **`DOS`**
  - `NV9X.INF`, `INSTALL.BAT` — Windows 98 SE INF installer and staging script
- **Extras:** `LICENSE` (MIT), `HARDWARE_TEST_MATRIX.md`, `tools/extract_gsp_firmware.py`

## Prerequisites & Installation
1. **BIOS settings:** Enable **CSM / Legacy BIOS** boot; set **Above 4G Decoding = Disabled** and **Resizable BAR = Disabled**.
2. **Stage proprietary GSP firmware locally (not bundled):** Extract `570.x` `GSPGA10X.BIN` using `tools/extract_gsp_firmware.py` from your own NVIDIA `570.x` driver / `linux-firmware` archive and copy it to `C:\WINDOWS\SYSTEM\GSPGA10X.BIN` (or place it alongside `INSTALL.BAT`).
3. **Install:** Extract `nv9x-win98se-v1.0.0.1.zip`, run `INSTALL.BAT`, then in Windows 98 SE open **Device Manager → Display adapters → Update Driver → Have Disk...** and select `C:\DRIVERS\NV9X\NV9X.INF`. Reboot and check `C:\NV9XBOOT.LOG`.

## Remaining Bare-Metal Bring-Up Items
- Replace `DIOC_VMHandle` in `src/vxd/vxd_entry.asm` with the Win98 VMM process token (`Get_Cur_Thread_Handle`) for multi-process isolation inside the System VM.
- Replace internal `nv9x_d3d_caps_t` serialization in `nv9x_d3d_get_driver_info` (`GUID_D3DExtendedCaps`) with stock `D3DHAL_D3DEXTENDEDCAPS` and add `GUID_GetDriverInfo2` (`D3DCAPS8`) for live Microsoft `D3D8.DLL`.
- Link Mesa `24.3.x` `stw_icd.c` against `src/gl/nvgl9x_winsys.c` via `scripts/build_mesa_nvc0.sh` to populate `NVGL9X.DLL`'s 336-entry `GLCLTPROCTABLE`.

## Checksum (`SHA-256`)
```text
b67a75115b490eaea1a4c446401ff5b5fb608e8e81b657362f1c619df11ef35a  nv9x-win98se-v1.0.0.1.zip
```
