# NV9X Windows 98 SE Release Binaries

This branch hosts prebuilt Windows 98 SE Deflate ZIP archives for [`atargalore/win98nv-driver`](https://github.com/atargalore/win98nv-driver) (see [`master`](https://github.com/atargalore/win98nv-driver/tree/master) for source code and build instructions).

## Latest Release — `v1.0.0.2`
- **Release Notes:** [v1.0.0.2](https://github.com/atargalore/win98nv-driver/releases/tag/v1.0.0.2) (commit `f884631`, `DriverVer=12/28/2026,1.0.0.2`)
- **Archive (`639K`):** [nv9x-win98se-v1.0.0.2.zip](https://github.com/atargalore/win98nv-driver/raw/release-binaries/nv9x-win98se-v1.0.0.2.zip)
- **Checksum:** [nv9x-win98se-v1.0.0.2.zip.sha256](https://github.com/atargalore/win98nv-driver/raw/release-binaries/nv9x-win98se-v1.0.0.2.zip.sha256)
- **Status:** Offline-verified (`16/16` CTest + `11/11` Python integrity tests). No bare-metal Win98 SE + RTX hardware pass has been run yet.
- **Supported GPUs:** 85 consumer `VEN_10DE` PCI IDs (49 desktop + 36 laptop across Ampere `GA102`–`GA107` and Ada `AD102`–`AD107`, including Max-Q pairs and Ada-silicon RTX 3050 A Laptop `2822`/`28A3`/`28E3`).

### Included Package (`nv9x/`)
- **13 driver & installer files:**
  - `NV9X.VXD`, `NV9X.DRV` — Ring-0 VxD (`0x7D90`, `r570` GSP-RM loader, MiniVDD VGA/Mode-X/VBE 1.2–3.0) & 16-bit NE display driver
  - `VBEAF.DRV`, `GLIDE2X.OVL` — DOS VBE/AF 2.0 accelerator & Watcom 32-bit DPMI DOS Glide 2.x
  - `NVDD32.DLL` — Shared-arena (`0xB0000000`) native DirectDraw 1–7 & Direct3D 3–8.1 HAL w/ Hardware T&L (zero WineD3D shims)
  - `GLIDE2X.DLL`, `GLIDE3X.DLL` — Dual-TMU Voodoo2 Glide 2.x & Glide 3.0
  - `SGL.DLL`, `SGLHW.INI` — PowerVR Series 1 (`PCX1`/`PCX2`, 142 alphabetical Matrox m3D `4.1.1.5` exports)
  - `NVGL9X.DLL` — Standalone OpenGL 1.5/2.1 WGL ICD (`12` `Drv*` exports)
  - `NV9X.CPL` — Control Panel applet & Display Properties shell extension (`NV9X`, `Direct3D`, `OpenGL`, `3dfx`, `PowerVR`, `DOS`)
  - `NV9X.INF`, `INSTALL.BAT` — Windows 98 SE INF installer and staging script
- **Extras:** `LICENSE` (MIT), `HARDWARE_TEST_MATRIX.md`, `tools/extract_gsp_firmware.py`

## Prerequisites & Installation
1. **BIOS settings:** Enable **CSM / Legacy BIOS** boot; set **Above 4G Decoding = Disabled** and **Resizable BAR = Disabled**.
2. **Laptop display routing:** Laptops require a hardware **MUX switch / dGPU-direct mode** (or an external display wired directly to the NVIDIA dGPU with BIOS primary VGA routing). MUXless Optimus laptops (`0x0302` 3D Controller without display output) cannot share iGPU scanout under Windows 98 SE.
3. **Stage proprietary GSP firmware locally (not bundled):** Extract `570.x` `GSPGA10X.BIN` using `tools/extract_gsp_firmware.py` from your own NVIDIA `570.x` driver / `linux-firmware` archive and copy it to `C:\WINDOWS\SYSTEM\GSPGA10X.BIN` (or place it alongside `INSTALL.BAT`).
4. **Install:** Extract `nv9x-win98se-v1.0.0.2.zip`, run `INSTALL.BAT`, then in Windows 98 SE open **Device Manager → Display adapters → Update Driver → Have Disk...** and select `C:\DRIVERS\NV9X\NV9X.INF`. Reboot and check `C:\NV9XBOOT.LOG`.

## Remaining Bare-Metal Bring-Up Items
- Replace `DIOC_VMHandle` in `src/vxd/vxd_entry.asm` with the Win98 VMM process token (`Get_Cur_Thread_Handle`) for multi-process isolation inside the System VM.
- Replace internal `nv9x_d3d_caps_t` serialization in `nv9x_d3d_get_driver_info` (`GUID_D3DExtendedCaps`) with stock `D3DHAL_D3DEXTENDEDCAPS` and add `GUID_GetDriverInfo2` (`D3DCAPS8`) for live Microsoft `D3D8.DLL`.
- Link Mesa `24.3.x` `stw_icd.c` against `src/gl/nvgl9x_winsys.c` via `scripts/build_mesa_nvc0.sh` to populate `NVGL9X.DLL`'s 336-entry `GLCLTPROCTABLE`.

## Checksum (`SHA-256`)
```text
5a11d5fd2df9e07e949eddcd2e8258ba6179220b93dbba83bd0baa06809ed8b9  nv9x-win98se-v1.0.0.2.zip
```

## Previous Releases
- [`v1.0.0.1`](https://github.com/atargalore/win98nv-driver/releases/tag/v1.0.0.1) — [nv9x-win98se-v1.0.0.1.zip](https://github.com/atargalore/win98nv-driver/raw/release-binaries/nv9x-win98se-v1.0.0.1.zip) (`SHA-256`: `b67a75115b490eaea1a4c446401ff5b5fb608e8e81b657362f1c619df11ef35a`)
