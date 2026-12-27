# NV9X Windows 98 SE NVIDIA RTX 3080 & RTX 40-Series Graphics Driver Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build and offline-verify a unified MIT-licensed Windows 98 SE (`4.10.2222A`) graphics driver stack (`NV9X`) for desktop NVIDIA GeForce RTX 3080 (`GA102`) and RTX 40-series (`AD102`–`AD107`, including SUPER SKUs) covering Ring-0 GSP-RM (`r570`) `nv9x.vxd`, 16-bit GDI `nv9x.drv`, DOS MiniVDD/VGA/Mode-X/VBE 1.2–3.0/VBE/AF 2.0, native DirectDraw 1–7 & Direct3D 3–8.1 HAL with full Hardware T&L (`nvdd32.dll`), Dual-TMU Voodoo2 Glide 2.x/3.0 (`GLIDE2X.DLL`/`.OVL`, `GLIDE3X.DLL`), PowerVR Series 1 (`SGL.DLL` + `SGLHW.INI`), OpenGL 1.5/2.1 ICD (`nvgl9x.dll`), and unified Control Panel applet + Display Properties shell extension (`nv9x.cpl`).

**Architecture:** A single frozen Ring-0 ABI (`include/nv9x_abi.h`) binds `nv9x.vxd` (Open Watcom 32-bit LE, surgical Nouveau-GSP `r570` port with `BAR1` 256 MB fixed partitions, High-VRAM buddy heap, and `*vdd` MiniVDD) to `nv9x.drv` (Open Watcom 16-bit NE), `vbeaf.drv`, `glide2x.ovl`, and user-mode 32-bit PE DLLs (`nvdd32.dll` shared-arena `0xB0000000` with embedded zero-dependency SM86/SM89 compiler, `glide2x.dll`/`glide3x.dll`, `sgl.dll`, `nvgl9x.dll`, and dual-entry `nv9x.cpl`). Because no physical Win98 SE + RTX test rig is connected, every task carries an automated host-side C/Python test gate (`ctest` + synthetic `nv9x_mock_hw` PCI/MMIO/GSP-RM device model + binary header/export validators) plus cross-compile outputs staged under `dist/nv9x/`.

**Tech Stack:** C99/C11, x86 NASM (`2.16.01`), CMake (`3.28.3`) + Ninja (`1.11.1`), `gcc-mingw-w64-i686` (`13.2.0`) + `windres`, Open Watcom v2 (`wcc386`/`wcc`/`wlink`, unpacked under `/home/antigravity/.local/opt/watcom`), `qemu-system-x86` (`8.2.2`), Python `3.12`, Mesa `24.3.x` `nvc0` cross-build script, MIT license.

**Spec:** `/home/antigravity/docs/superpowers/specs/2026-12-26-win98se-nvidia-rtx30-40-driver-design.md`

---

## Global Constraints

- Target OS: Windows 98 SE (`4.10.2222A`), 32-bit x86 host, CSM / Legacy BIOS boot with `Above 4G Decoding = Disabled` and `Resizable BAR = Disabled`; `nv9x.vxd` fails closed to `C:\NV9XBOOT.LOG` if `BAR0` (16 MB) or `BAR1` (256 MB) is `>= 4 GB` or `BAR1 < 256 MB`.
- PCI vendor/device IDs (`0x10DE`): `GA102` (`0x2203`, `0x2204`, `0x2206`, `0x2207`, `0x2208`, `0x220A`, `0x2216`), `AD102` (`0x2684`, `0x2685`, `0x2689`), `AD103` (`0x2702`, `0x2704`, `0x2705`, `0x2709`), `AD104` (`0x2782`, `0x2783`, `0x2786`, `0x2788`), `AD106`/`AD107` (`0x2803`, `0x2805`, `0x2808`, `0x2882`).
- Shared GPU classes: `FERMI_TWOD_A` (`0x902D`), `KEPLER_INLINE_TO_MEMORY_B` (`0xA140`), `AMPERE_DMA_COPY_B` (`0xC7B5` — **never** `0xC8B5` Hopper), `AMPERE_USERMODE_A` (`0xC561`), `AMPERE_CHANNEL_GPFIFO_A` (`0xC56F`), `GV100_DISP_CAPS` (`0xC373`), `GA102_DISP_CURSOR` (`0xC67A`), `GA102_DISP_WINDOW_IMM_CHANNEL_DMA` (`0xC67B`), `GA102_DISP_WINDOW_CHANNEL_DMA` (`0xC67E`).
- Divergent GPU classes: `GA102` (`ga1xx_gpu`, SM86) uses `GA102_DISP` (`0xC670`), `GA102_DISP_CORE_CHANNEL_DMA` (`0xC67D`), `AMPERE_B` (`0xC797`), `AMPERE_COMPUTE_B` (`0xC7C0`); `AD10x` (`ad10x_gpu`, SM89) uses `AD102_DISP` (`0xC770`), `AD102_DISP_CORE_CHANNEL_DMA` (`0xC77D`), `ADA_A` (`0xC997`), `ADA_COMPUTE_A` (`0xC9C0`).
- Fixed 256 MB `BAR1` partition map: `0x00000000` (32 MB Scanout WC), `0x02000000` (32 MB DOS VBE/VGA WC), `0x04000000` (64 MB DDraw Flip / dynamic VB/IB/CB ring WC), `0x08000000` (127 MB Lockable WC + `0x0FF00000` 1 MB UC semaphores/notifiers); High VRAM GPU-only heap `[0x10000000 .. total_vram - wpr2_size)`.
- Ring-0 constraints: Private VxD ID `0x7D90`, zero multi-MB `PAGECONTIG` allocations (4 KB `PAGEFIXED` `radix3` scatter-gather freed immediately after `GSP_INIT_DONE`), `< 8 MB` steady-state Ring-0 RAM, `<= 512`-byte stack frames (`-Wframe-larger-than=512`), zero post-GSP card VBIOS `INT 10h` calls, pinned `570.x` (`r570`) GSP-RM RPC line, 1500 ms `WarmDosUnload=1` watchdog timeout, `BringupStage=1..7` fail-closed gate, `C:\NV9XBOOT.LOG` capped at 256 KB with `SerialLog=1` COM1 `0x3F8` mirror.
- Shared-arena & DDI constraints: `nvdd32.dll` linked at `--image-base 0xB0000000` and post-processed with `tools/makeshared` (`IMAGE_SCN_MEM_SHARED` + PE checksum); zero shared Win32 VxD `HANDLE`s across processes (PID-keyed table); zero WineD3D shim replacement of stock Microsoft `DDRAW.DLL`/`D3DIM*.DLL`/`D3D8.DLL`; `nv9x.cpl` exports both `CPlApplet` (regular Control Panel `"NV9X Graphics"`) and COM `IShellPropSheetExt` (`CLSID {7D90C001-4E56-3958-9853-454746583031}`).
- Licensing & firmware hygiene: MIT repository license; zero code copied from GPL-3.0 (`velocity9x`) or unlicensed (`open_nvx_windows`) repos; zero proprietary NVIDIA firmware binaries committed to git (`GSPGA10X.BIN` staged externally by `tools/extract_gsp_firmware.py`).

## Review Focus

1. **Corrupt, truncated, or wrong-branch (`535.x` vs `570.x`) `GSPGA10X.BIN` or missing VBIOS `FWSEC-FRTS` image** — must free 100% of allocated 4 KB `PAGEFIXED` staging pages, log the failure stage to `C:\NV9XBOOT.LOG`, and fail closed without writing `WPR2`/`SEC2` launch registers (pinned in **Task 4**: `test_gsp_corrupt_or_wrong_version_fw_frees_all_pages_and_fails_closed`).
2. **Multi-process `0xB0000000` shared-arena `nvdd32.dll` crash mid-frame** — process exit / `DESTROY_PROCESS` must drain and free only the dead PID's VxD BOs, channels, and handles without invalidating a surviving peer PID's handles or reusing a peer's Win32 VxD `HANDLE` (pinned in **Task 3**: `test_vxd_pid_destroy_reclaims_bos_and_channels_without_touching_peer_pid` and **Task 9**: `test_nvdd32_per_pid_handle_table_isolation`).
3. **Signed-32-bit VRAM overflow in legacy DX3–DX7 games & dynamic VB `DISCARD` ring wraparound while older draws are in flight** — `DDCAPS.dwVidMemTotal`/`dwVidMemFree` must stay capped (`<= 512 MB`, bit 31 clear) regardless of 10–24 GB card VRAM, and ring wraparound must wait on the overwritten region's fence instead of clobbering active GPU vertices (pinned in **Task 9**: `test_ddraw_vram_cap_never_sets_sign_bit` and **Task 10**: `test_vb_discard_ring_wrap_respects_inflight_fence`).
4. **Mixed biased (`+12582912.0f` / `3 << 18`) Glide 2.x HUD vertices and unbiased negative guard-band (`-0.25f`) 3D vertices in one frame** — selective bias stripping must only strip values near `12582912.0f`, snap to `S12.4`, and shift `+0.5f` to GPU half-integer raster centers without corrupting negative guard-band coordinates (pinned in **Task 13**: `test_glide2x_selective_snap_bias_and_negative_guardband_coords`).
5. **Classic OpenGL `GL_EXTENSIONS` buffer overflow (`> 4 KB`) and dual `desk.cpl` + `control.exe nv9x.cpl,,3` invocation** — `LimitExtensions4KB=1` must truncate strictly `< 4096` bytes on a whitespace token boundary, dual `HKR` + `Controls Folder\Display` `AddPages` calls on one property sheet must deduplicate to exactly 6 pages, and `CPL_STARTWPARMS` must select the requested numeric or named tab (pinned in **Task 15**: `test_gl_extension_string_limiter_truncates_on_token_boundary_under_4096` and **Task 16**: `test_cpl_dual_shellex_deduplicates_six_pages`, `test_cpl_applet_inquire_and_startwparms_tab_select`).

---

## File Structure

| Path | Responsibility |
|---|---|
| `scripts/setup_toolchain.sh` | Installs Ubuntu `mingw-w64-i686`/`nasm`/`qemu`/`meson`/`mako` packages and unpacks Open Watcom v2 Linux x64 snapshot into `/home/antigravity/.local/opt/watcom`. |
| `scripts/build_mesa_nvc0.sh` | Cross-build driver script pinning Mesa `24.3.x` `nvc0` (`0x170` Ampere + `0x190` Ada, C/C++ only, no Rust/NAK/Vulkan) against `nv9x_gl_winsys`. |
| `cmake/toolchains/mingw-i686.cmake` | CMake toolchain file targeting `i686-w64-mingw32-gcc` / `windres`. |
| `CMakeLists.txt`, `Makefile` | Top-level host test suite (`ctest`), `tools/`, PE DLL/CPL cross-builds, Open Watcom `nv9x.vxd`/`nv9x.drv`/`glide2x.ovl`/`vbeaf.drv` orchestration, and `dist/nv9x/` staging. |
| `include/nv9x_abi.h` | Frozen Ring-0 <-> user-mode IOCTL contract (`NV9X_IOCTL_*`), `BAR1` partition offsets, VxD ID `0x7D90`, and fixed-width payload structs. |
| `include/nv9x_pci_ids.h` | `GA102` and `AD102`–`AD107` PCI device table and class ID descriptors (`ga1xx_gpu` / `ad10x_gpu`). |
| `include/nv9x_config.h`, `src/common/nv9x_config.c` | Unified `HKLM\Software\NV9X` schema defaults, bounds clamping, KV parser/serializer, and `SGLHW.INI` formatter shared by VxD, DLLs, and `nv9x.cpl`. |
| `include/nv9x_pushbuf.h` | Inline-method GPFIFO / `FERMI_TWOD_A` / `AMPERE_DMA_COPY_B` / `AMPERE_B` / `ADA_A` pushbuffer packet helpers. |
| `src/vxd/vxd_platform.h` | Portable Ring-0 OS/HW ops vtable (PCI config, MSR/PAT, VMM `PAGEFIXED`, `IFSMgr` file I/O, timer, IRQ, MMIO, `*vdd`) allowing full host-side mocking. |
| `src/vxd/pci_bar_pat.c` | `< 4 GB` BAR0/BAR1 validation, `NV_PMC_BOOT_0`/`42` chip ID probe, `IA32_CR_PAT` `WC` slot setup + MTRR fallback, bounded `C:\NV9XBOOT.LOG` + COM1 logger. |
| `src/vxd/vram_vmm.c` | `BAR1` 4-partition + High-VRAM 64 KB buddy allocator, 40-bit GPU VA mapper, per-PID handle table, kernel `0xC7B5` CE DMA & `0x902D` 2D blit helpers. |
| `src/vxd/gsp_radix3.c` | Streaming 4 KB `PAGEFIXED` `radix3` scatter-gather loader, ELF/signature validator, and full-release teardown. |
| `src/vxd/gsp_boot_rpc.c` | `FWSEC-FRTS` WPR2 carveout, `SEC2`/RISC-V GSP `r570` boot, `cmdq`/`msgq` chunked RPC, channel create/submit, and 1500 ms `WarmDosUnload=1` watchdog. |
| `src/vxd/nvdisplay.c` | `GA102_DISP`/`AD102_DISP` EDID probe, modeset (single-buffered 4K32 / double-buffered `<= 1440p32`), 64×64 ARGB cursor, 256×16-bit RGB gamma LUT, vblank counter. |
| `src/vxd/dos_3d_blit.c` | Minimal `AMPERE_B`/`ADA_A` channel with pre-assembled SM86/SM89 planar Mode-X un-swizzle, CLUT expansion, and aspect/integer/stretch scaler shaders. |
| `src/vxd/minivdd_vga.c` | `*vdd` MiniVDD registration, virtual VGA registers (`3B4h–3DFh`, `3C0h–3CFh`, `3DAh`), Text/CGA/EGA/VGA/Mode-X dirty-page tracker, focus restore. |
| `src/vxd/vbe30.c`, `src/vxd/vbe_pm16.asm` | Synthetic VESA VBE 1.2/2.0/3.0 (`4F00h–4F0Bh`), `<= 32 MB` cap, `BAR1` WC LFB, `A0000h` 64 KB bank remap, and `4F0Ah` PM table. |
| `src/vxd/vxd_entry.asm`, `src/vxd/vxd_main.c` | Win98 LE VxD header (`0x7D90`), `BringupStage=1..7` state machine, PM API & `Win32_DeviceIoControl` dispatcher. |
| `src/drv16/drv16_entry.asm`, `src/drv16/nv9x_drv.c`, `src/drv16/nv9x_drv.def` | 16-bit NE GDI display driver (`__loadds`), `DIBENG` fallback, `0x902D` blits, cursor, `DCICOMMAND`/`GetDriverInfo` thunking. |
| `src/dos/vbeaf_hdr.asm`, `src/dos/vbeaf_drv.c` | VBE/AF 2.0 relocatable driver (`C:\VBEAF.DRV`) backed by `0x902D`/`0xC7B5` Ring-0 calls. |
| `tools/extract_gsp_firmware.py` | Deterministic SHA-256-verified extractor staging `GSPGA10X.BIN` and booter images from user-supplied `570.x` driver / `linux-firmware` archives. |
| `tools/makeshared.c` | Sets `IMAGE_SCN_MEM_SHARED` on `0xB0000000` PE sections and recomputes the PE optional-header checksum. |
| `src/dd32/dd32_shared.h`, `src/dd32/ddraw_hal.c` | PID-keyed VxD handle resolver and native DirectDraw 1–7 HAL (`DDHAL_*`, surface router, capped `DDCAPS`, `Blt`, `Flip`, `Overlay`, `GammaRamp`). |
| `src/dd32/d3d_vb_ring.c` | Driver-managed hardware VB/IB allocator with fence-safe `BAR1` `DISCARD`/`NOOVERWRITE` upload ring and High-VRAM static staging. |
| `src/dd32/sm8x_ir.h`, `src/dd32/sm8x_frontend.c`, `src/dd32/sm8x_encode.c` | Zero-dependency IR + optimizer + 128-bit `SM86`/`SM89` SASS encoder (fixed-function T&L, `vs.1.0`/`1.1`, `ps.1.1–1.4`, Glide combine, PowerVR shade) + 8 MB LRU cache. |
| `src/dd32/d3d_hal_dp2.c`, `src/dd32/nvdd32.def` | Direct3D 3/5/6/7/8.1 `Execute` + `DrawPrimitives2` HAL, `GUID_D3DExtendedCaps` / `D3DCAPS8` Hardware T&L, TIC/TSC pools, per-resource `last_fence`. |
| `src/glide/glide_core.h`, `src/glide/glide_core.c`, `src/glide/glide2x_win32.c`, `src/glide/glide3x_win32.c`, `src/glide/glide2x_dos.c`, `src/glide/glide2x.def`, `src/glide/glide3x.def` | Authentic Dual-TMU Voodoo2 `GLIDE2X.DLL`/`.OVL` (`3 << 18` selective bias strip, `S12.4` snap, `+0.5f` pixel center) and direct `GLIDE3X.DLL`. |
| `src/pvr/sgl_exports.def`, `src/pvr/sgl_ini.c`, `src/pvr/sgl_frontend.c`, `src/pvr/sgl_nv9x_backend.c` | PowerVR Series 1 `SGL.DLL` (142 alphabetical Matrox m3D `4.1.1.5` exports, `SGLHW.INI` defaults, `D32FS8` `fInvW`, two-sided stencil shadows, PCX2 intensity-Gouraud, zero-copy DDraw). |
| `src/gl/nvgl9x_winsys.h`, `src/gl/nvgl9x_winsys.c`, `src/gl/nvgl9x_icd.c`, `src/gl/nvgl9x.def` | OpenGL 1.5/2.1 WGL ICD (`Drv*` exports), thin `nv9x` BO/GPFIFO winsys bridge for Mesa `24.3.x` `nvc0`, GL version clamp, 4 KB extension-string limiter. |
| `src/cpl/nv9x_cpl.h`, `src/cpl/nv9x_cpl.rc`, `src/cpl/nv9x_cpl_main.c`, `src/cpl/nv9x_cpl_pages.c`, `src/cpl/nv9x_cpl.def` | Unified `%11%\nv9x.cpl` exporting `CPlApplet` (regular Control Panel `"NV9X Graphics"`) + COM `IShellPropSheetExt` (`desk.cpl` Advanced) sharing 6 Win32 dialog tabs. |
| `inf/nv9x.inf`, `inf/install.bat` | Win98 SE INF installer copying all binaries, seeding `HKLM\Software\NV9X\*`, registering `nv9x.cpl` `CLSID` + dual `PropertySheetHandlers` + `SGLHW.INI`. |
| `tests/mock/nv9x_mock_hw.h`, `tests/mock/nv9x_mock_hw.c`, `tests/test_*.c`, `tests/test_*.py` | Host-side synthetic PCI/BAR/MMIO/GSP-RM device model and full Milestone 1–4 + package-integrity automated test suite. |
| `docs/HARDWARE_TEST_MATRIX.md` | Bare-metal / VFIO test checklist for physical RTX 3080 (`GA102`) and RTX 40-series (`AD10x`) cards. |

---

## Milestone 1 — Core Ring-0 GSP-RM VxD & 2D GDI Desktop

### Task 1: Cross-Toolchain Bootstrap, Frozen Ring-0 ABI, PCI Matrix, & Unified Config

**Files:**
- Create: `scripts/setup_toolchain.sh`
- Create: `cmake/toolchains/mingw-i686.cmake`
- Create: `CMakeLists.txt`
- Create: `Makefile`
- Create: `include/nv9x_abi.h`
- Create: `include/nv9x_pci_ids.h`
- Create: `include/nv9x_config.h`
- Create: `include/nv9x_pushbuf.h`
- Create: `src/common/nv9x_config.c`
- Create: `tests/test_m1_abi_and_pci.c`

**Interfaces:**
- Consumes: Spec §4, §5.2, §7.2 item 4, §7.8 item 3.
- Produces:
  - Constants: `NV9X_VXD_ID (0x7D90)`, `NV9X_ABI_VERSION (1u)`, `NV9X_BAR0_SIZE (0x01000000u)`, `NV9X_BAR1_SIZE (0x10000000u)`, `NV9X_BAR1_SCANOUT_OFF (0x00000000u)`, `NV9X_BAR1_DOS_OFF (0x02000000u)`, `NV9X_BAR1_FLIP_OFF (0x04000000u)`, `NV9X_BAR1_LOCKABLE_OFF (0x08000000u)`, `NV9X_BAR1_UC_OFF (0x0FF00000u)`, `NV9X_HIGH_VRAM_OFF (0x10000000u)`, IOCTL codes `NV9X_IOCTL_GET_CAPS`..`NV9X_IOCTL_GLIDE_DISPATCH` including `NV9X_IOCTL_SET_GAMMA_LUT` and `NV9X_IOCTL_RELOAD_CONFIG`.
  - Structs: `nv9x_gpu_desc_t`, `nv9x_caps_t`, `nv9x_bo_alloc_req_t`, `nv9x_dma_copy_req_t`, `nv9x_chan_submit_req_t`, `nv9x_gamma_lut_t`, `nv9x_config_t`, `nv9x_pb_t`.
  - `const nv9x_gpu_desc_t *nv9x_lookup_pci_id(uint16_t vendor, uint16_t device);`
  - `void nv9x_config_init_defaults(nv9x_config_t *cfg);`
  - `int nv9x_config_set_kv(nv9x_config_t *cfg, const char *section, const char *key, uint32_t value);`
  - `int nv9x_config_get_kv(const nv9x_config_t *cfg, const char *section, const char *key, uint32_t *out_value);`
  - `size_t nv9x_config_format_sglhw_ini(const nv9x_config_t *cfg, char *buf, size_t cap);`
  - `int nv9x_pb_emit(nv9x_pb_t *pb, uint32_t subc, uint32_t method, uint32_t count, const uint32_t *words);`

- [ ] **Step 1: Write `scripts/setup_toolchain.sh`, `cmake/toolchains/mingw-i686.cmake`, `CMakeLists.txt`, `Makefile`, and run toolchain install**
  Install `gcc-mingw-w64-i686`, `g++-mingw-w64-i686`, `binutils-mingw-w64-i686`, `nasm`, `qemu-system-x86`, `meson`, and `python3-mako` via `sudo apt-get install -y`, and fetch/unpack `open-watcom/open-watcom-v2` release asset `ow-snapshot.tar.xz` into `/home/antigravity/.local/opt/watcom` (skipping re-download if `wcc386` already exists). Run: `bash scripts/setup_toolchain.sh && i686-w64-mingw32-gcc --version && nasm -v && /home/antigravity/.local/opt/watcom/binl64/wcc386 -? | head -n 3`. Expected: all three tools print version banners with exit `0`.

- [ ] **Step 2: Write failing test `tests/test_m1_abi_and_pci.c`**
  Assert:
  - `_Static_assert` on `nv9x_caps_t`, `nv9x_bo_alloc_req_t`, `nv9x_gamma_lut_t`, `nv9x_chan_submit_req_t` exact 4/8-byte aligned packed sizes matching 32-bit x86 ABI.
  - All 7 `GA102` IDs (`0x2203`, `0x2204`, `0x2206`, `0x2207`, `0x2208`, `0x220A`, `0x2216`) map to `cls_3d == 0xC797`, `cls_disp == 0xC670`, `cls_ce == 0xC7B5`, `sm_arch == 0x86`.
  - All 15 `AD10x` IDs (`0x2684`, `0x2685`, `0x2689`, `0x2702`, `0x2704`, `0x2705`, `0x2709`, `0x2782`, `0x2783`, `0x2786`, `0x2788`, `0x2803`, `0x2805`, `0x2808`, `0x2882`) map to `cls_3d == 0xC997`, `cls_disp == 0xC770`, `cls_ce == 0xC7B5`, `sm_arch == 0x89`.
  - Unknown device `(0x10DE, 0xFFFF)` and non-NVIDIA `(0x1002, 0x2206)` return `NULL`.
  - `nv9x_config_init_defaults` sets `warm_dos_unload == 1`, `enable_hw_tnl == 1`, `reported_vram_mb == 256`, `limit_extensions_4kb == 1`, `voodoo2_pixel_center_fix == 1`, `strip_snap_bias == 1`, `full_rgb_gouraud == 0`, `pvr_region_size == 32`, `vbe_vram_mb == 32`, `enable_tray_icon == 0`.
  - Out-of-range `nv9x_config_set_kv` values clamp safely (`ReportedVramMB=9999 -> 512`, `VbeVramMB=128 -> 32`, `GammaMilli=100 -> 500`, `MaxPendingFrames=9 -> 3`), and `nv9x_config_format_sglhw_ini` contains `SW_XRegionSize=32` and `SW_YRegionSize=32`.
  - `nv9x_pb_emit` encodes Volta/Ampere/Ada inline increasing-method header `(2u << 29) | (count << 16) | (subc << 13) | (method >> 2)`.

- [ ] **Step 3: Run test to verify it fails**
  Run: `cmake -B build -G Ninja && cmake --build build --target test_m1_abi_and_pci`
  Expected: FAIL (missing headers / symbols).

- [ ] **Step 4: Implement `include/nv9x_abi.h`, `include/nv9x_pci_ids.h`, `include/nv9x_config.h`, `include/nv9x_pushbuf.h`, and `src/common/nv9x_config.c`**
  Use strictly fixed-width `<stdint.h>` types and packed structs; define zero floating-point operations inside `src/common/nv9x_config.c` so `nv9x.vxd` links cleanly without x87 state in Ring-0.

- [ ] **Step 5: Run tests and commit**
  Run: `cmake -B build -G Ninja && cmake --build build --target test_m1_abi_and_pci && ctest --test-dir build -R test_m1_abi_and_pci --output-on-failure`
  Expected: PASS.
  ```bash
  git add scripts/setup_toolchain.sh cmake/ CMakeLists.txt Makefile include/ src/common/ tests/test_m1_abi_and_pci.c
  git commit -m "feat(m1): add toolchain bootstrap, frozen nv9x_abi, PCI matrix, and unified config"
  ```

---

### Task 2: Ring-0 Platform Abstraction, Synthetic HW Mock, PCI `< 4 GB` BAR Guard, PAT WC, & Boot Logger

**Files:**
- Create: `src/vxd/vxd_platform.h`
- Create: `src/vxd/pci_bar_pat.c`
- Create: `src/vxd/vxd_main.c`
- Create: `tests/mock/nv9x_mock_hw.h`
- Create: `tests/mock/nv9x_mock_hw.c`
- Create: `tests/test_m1_pci_pat_bootstage.c`

**Interfaces:**
- Consumes: `include/nv9x_abi.h`, `include/nv9x_pci_ids.h`, `include/nv9x_config.h`.
- Produces:
  - `typedef struct nv9x_vxd_ops { ... } nv9x_vxd_ops_t;` (PCI read/write, CPUID, MSR read/write, PTE modify, VMM alloc/free `PAGEFIXED` 4 KB, `R0_Open/Read/Close`, MMIO read/write32, `log_emit`, `now_ms`, `*vdd` register, IRQ hook).
  - `int nv9x_log_write(nv9x_device_t *dev, const char *stage, const char *fmt, ...);`
  - `int nv9x_pci_claim_and_map(nv9x_device_t *dev);`
  - `int nv9x_pat_enable_wc(nv9x_device_t *dev);`
  - `int nv9x_vxd_init_to_stage(nv9x_device_t *dev, uint32_t max_stage);`
  - `int nv9x_vxd_ioctl(nv9x_device_t *dev, uint32_t pid, uint32_t code, const void *in_buf, uint32_t in_len, void *out_buf, uint32_t out_len, uint32_t *bytes_ret);`
  - `void nv9x_mock_hw_init(nv9x_mock_hw_t *hw, uint16_t pci_dev_id, uint64_t bar0, uint64_t bar1, uint64_t bar1_size, uint64_t vram_bytes);`

- [ ] **Step 1: Write failing test `tests/test_m1_pci_pat_bootstage.c`**
  Assert:
  - `test_bar_above_4gb_fails_closed`: `bar0 = 0x100000000ULL` returns `-ERANGE`, leaves `dev->bar0_lin == NULL`, writes `"BAR0 >= 4GB"` to boot log; same check for `bar1 = 0x200000000ULL` and `bar1_size = 0x08000000ULL` (`< 256 MB`).
  - `test_primary_vga_selection_ignores_secondary_gpu`: with two `0x10DE` cards present, claims the one with PCI Command IO+MEM and VGA-enable bit set.
  - `test_pat_sets_slot4_wc_and_preserves_slots_0_to_3`: MSR `0x277` low 32 bits unchanged, bits `39:32` set to `0x01`, `BAR1` WC partitions (`0x00000000..0x0FEFFFFF`) marked `WC`, `0x0FF00000..0x0FFFFFFF` and `BAR0` stay `UC`. No-PAT CPU falls back to MTRR or logs `"WC disabled"` without failing init.
  - `test_log_caps_at_256kb_and_mirrors_com1`: writing 300 KB keeps bounded `<= 262144` bytes; `SerialLog=1` mirrors bytes to mock COM1 `0x3F8`.
  - `test_bringup_stage_1_and_2_halt_cleanly`: `max_stage=1` stops after `PCI`/`BAR`; `max_stage=2` stops after `PAT` without issuing firmware file reads.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m1_pci_pat_bootstage`
  Expected: FAIL (missing source files / symbols).

- [ ] **Step 3: Implement `src/vxd/vxd_platform.h`, `tests/mock/nv9x_mock_hw.{h,c}`, `src/vxd/pci_bar_pat.c`, and `src/vxd/vxd_main.c`**
  Wire `-Wframe-larger-than=512` (and `-Werror` on frame size) for `src/vxd/*.c` in `CMakeLists.txt`. Dispatch `NV9X_IOCTL_GET_CAPS` and `NV9X_IOCTL_RELOAD_CONFIG` (bumping `dev->config_gen`) in `nv9x_vxd_ioctl`.

- [ ] **Step 4: Run test to verify it passes**
  Run: `cmake --build build --target test_m1_pci_pat_bootstage && ctest --test-dir build -R test_m1_pci_pat_bootstage --output-on-failure`
  Expected: PASS with zero frame-size warnings `> 512` bytes.

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt src/vxd/vxd_platform.h src/vxd/pci_bar_pat.c src/vxd/vxd_main.c tests/mock/ tests/test_m1_pci_pat_bootstage.c
  git commit -m "feat(m1): add Ring-0 platform abstraction, BAR<4GB guard, PAT WC, and boot logger"
  ```

---

### Task 3: `BAR1` 4-Partition + High-VRAM Buddy Allocator, 40-Bit GPU VA Manager, Per-PID Handle Table, & Kernel `CE`/`2D` Submission

**Files:**
- Create: `src/vxd/vram_vmm.c`
- Modify: `src/vxd/vxd_main.c` (wire `BO_*` and `BLIT_2D` IOCTLs + `nv9x_pid_cleanup`)
- Create: `tests/test_m1_vram_vmm.c`

**Interfaces:**
- Consumes: `nv9x_device_t`, `nv9x_pb_emit`, `nv9x_bo_alloc_req_t`, `nv9x_dma_copy_req_t`.
- Produces:
  - `int nv9x_mm_init(nv9x_device_t *dev, uint64_t total_vram, uint64_t wpr2_lo);`
  - `int nv9x_bo_alloc(nv9x_device_t *dev, uint32_t pid, uint32_t heap, uint64_t size, uint32_t align, uint32_t *out_handle, uint64_t *out_gpu_va, uint64_t *out_vram_off);`
  - `int nv9x_bo_free(nv9x_device_t *dev, uint32_t pid, uint32_t handle);`
  - `int nv9x_bo_dma_copy(nv9x_device_t *dev, uint32_t pid, const nv9x_dma_copy_req_t *req);`
  - `int nv9x_blit_2d(nv9x_device_t *dev, uint32_t pid, const nv9x_blit2d_req_t *req);`
  - `uint32_t nv9x_pid_cleanup(nv9x_device_t *dev, uint32_t pid);` (returns count of reclaimed objects)

- [ ] **Step 1: Write failing test `tests/test_m1_vram_vmm.c`**
  Assert:
  - `BAR1` allocations stay strictly inside `0x00000000..0x01FFFFFF` (Scanout), `0x02000000..0x03FFFFFF` (DOS), `0x04000000..0x07FFFFFF` (Flip/Ring), `0x08000000..0x0FEFFFFF` (Lockable WC), `0x0FF00000..0x0FFFFFFF` (UC Notifier).
  - High-VRAM allocations on a mocked 10 GB RTX 3080 (`wpr2_lo = 0x276000000ULL`) land in `[0x10000000, 0x276000000)` with 64 KB alignment (4 KB sub-slab for `<= 4096` byte descriptors) and buddy-coalesce back to full free space after free.
  - Invalid cross-heap overflow returns `-ENOMEM` without corrupting neighbor blocks.
  - `nv9x_bo_dma_copy` emits `AMPERE_DMA_COPY_B` (`0xC7B5`) launch methods (never `0xC8B5`); `nv9x_blit_2d` emits `FERMI_TWOD_A` (`0x902D`) `PATCOPY`/`SRCCOPY` methods.
  - **`test_vxd_pid_destroy_reclaims_bos_and_channels_without_touching_peer_pid` (Review Focus #2):** PID `100` allocates 4 BOs across `BAR1` and High VRAM; PID `200` allocates 3 BOs; `nv9x_pid_cleanup(dev, 100)` returns `4`, frees all PID `100` blocks back to the buddy heap, rejects subsequent `nv9x_bo_free(dev, 100, h_from_200)` with `-EPERM`, and leaves all 3 PID `200` BOs valid.
  - Steady-state Ring-0 allocator metadata footprint stays `< 8 MB` (`8 * 1024 * 1024` bytes).

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m1_vram_vmm`
  Expected: FAIL (missing `vram_vmm.c`).

- [ ] **Step 3: Implement `src/vxd/vram_vmm.c` and hook IOCTLs in `src/vxd/vxd_main.c`**
  Use fixed-bucket buddy freelists in pre-allocated static pool arrays (keeping Ring-0 stack frames `<= 512` bytes) and a 4-level 40-bit GPU VA page-table descriptor array per device.

- [ ] **Step 4: Run test to verify it passes**
  Run: `cmake --build build --target test_m1_vram_vmm && ctest --test-dir build -R test_m1_vram_vmm --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add src/vxd/vram_vmm.c src/vxd/vxd_main.c tests/test_m1_vram_vmm.c
  git commit -m "feat(m1): add BAR1/High-VRAM buddy allocator, GPU VA, per-PID cleanup, and CE/2D helpers"
  ```

---

### Task 4: 4 KB `PAGEFIXED` `radix3` Loader, `FWSEC-FRTS` WPR2, GSP-RM `r570` RPC, `WarmDosUnload`, & `extract_gsp_firmware.py`

**Files:**
- Create: `src/vxd/gsp_radix3.c`
- Create: `src/vxd/gsp_boot_rpc.c`
- Create: `tools/extract_gsp_firmware.py`
- Modify: `src/vxd/vxd_main.c` (wire stages 3–5, `CHAN_*` IOCTLs, `System_Exit` warm unload)
- Create: `tests/test_m1_gsp_rpc.c`
- Create: `tests/test_m1_firmware_tool.py`

**Interfaces:**
- Consumes: `nv9x_vxd_ops_t`, `nv9x_mm_init`, `nv9x_mock_hw_t`.
- Produces:
  - `int nv9x_radix3_build_from_file(nv9x_device_t *dev, const char *path, uint32_t expected_branch, nv9x_radix3_t *out);`
  - `void nv9x_radix3_free(nv9x_device_t *dev, nv9x_radix3_t *r);`
  - `int nv9x_fwsec_carve_wpr2(nv9x_device_t *dev, uint64_t *out_wpr2_lo, uint64_t *out_wpr2_hi);`
  - `int nv9x_gsp_boot_r570(nv9x_device_t *dev, const char *fw_path);`
  - `int nv9x_gsp_rpc_call(nv9x_device_t *dev, uint32_t fn, const void *req, uint32_t req_len, void *rsp, uint32_t *rsp_len);`
  - `int nv9x_chan_create(nv9x_device_t *dev, uint32_t pid, uint32_t cls_3d, uint32_t *out_chan_handle);`
  - `int nv9x_chan_submit(nv9x_device_t *dev, uint32_t pid, const nv9x_chan_submit_req_t *req, uint64_t *out_fence);`
  - `int nv9x_gsp_warm_unload(nv9x_device_t *dev, uint32_t timeout_ms);`

- [ ] **Step 1: Write failing tests `tests/test_m1_gsp_rpc.c` and `tests/test_m1_firmware_tool.py`**
  Assert:
  - `test_radix3_48mb_uses_only_4kb_pagefixed_and_frees_on_init_done`: 48 MB synthetic `GSPGA10X.BIN` invokes `alloc_page_4k` (0 `PAGECONTIG` calls), builds a 2-level `radix3` table (`lvl0 -> lvl1 -> lvl2`), waits for `GSP_INIT_DONE`, and asserts `live_staging_pages == 0` afterward.
  - **`test_gsp_corrupt_or_wrong_version_fw_frees_all_pages_and_fails_closed` (Review Focus #1):** truncated ELF, flipped signature byte, wrong branch `535.113.01` (vs expected `570`), and missing VBIOS `FWSEC-FRTS` header each return negative error, assert `live_staging_pages == 0`, log failure reason, and verify zero writes to `SEC2` / `WPR2` launch registers.
  - `test_gsp_rpc_chunks_messages_over_4kb`: 12 KB RPC request splits across continuation frames and reassembles 10 KB response intact.
  - `test_warm_dos_unload_watchdog_1500ms_fallback`: when mock `booter_unload` completes in 100 ms, returns `0` with `WPR2` unlocked and VGA mode `03h` restored; when mock stalls past 1500 ms, returns `-ETIMEDOUT` at `<= 1600 ms`, logs timeout, and never loops forever.
  - `test_m1_firmware_tool.py`: extracts a synthetic archive containing `gsp_ga10x.bin`, verifies SHA-256 manifest output and `GSPGA10X.BIN` staging, rejects checksum mismatch with non-zero exit.

- [ ] **Step 2: Run tests to verify they fail**
  Run: `cmake --build build --target test_m1_gsp_rpc && python3 -m unittest tests/test_m1_firmware_tool.py`
  Expected: FAIL (missing implementations).

- [ ] **Step 3: Implement `src/vxd/gsp_radix3.c`, `src/vxd/gsp_boot_rpc.c`, `tools/extract_gsp_firmware.py`, and wire into `src/vxd/vxd_main.c`**
  Reference MIT `drm/nouveau` `r535`/`r570` `radix3` + `cmdq`/`msgq` framing and `NVIDIA/open-gpu-kernel-modules` `570.x` published RPC header IDs. Keep `r570` version header check explicit inside `nv9x_radix3_build_from_file`.

- [ ] **Step 4: Run tests to verify they pass**
  Run: `cmake --build build --target test_m1_gsp_rpc && ctest --test-dir build -R test_m1_gsp_rpc --output-on-failure && python3 -m unittest tests/test_m1_firmware_tool.py`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add src/vxd/gsp_radix3.c src/vxd/gsp_boot_rpc.c src/vxd/vxd_main.c tools/extract_gsp_firmware.py tests/test_m1_gsp_rpc.c tests/test_m1_firmware_tool.py
  git commit -m "feat(m1): add PAGEFIXED radix3 GSP-RM r570 boot, chunked RPC, warm unload watchdog, and firmware tool"
  ```

---

### Task 5: `NVDisplay` Modesetting/Cursor/Gamma, 16-Bit `nv9x.drv`, `nv9x.vxd` LE Link, & `nv9x.inf`

**Files:**
- Create: `src/vxd/nvdisplay.c`
- Create: `src/vxd/vxd_entry.asm`
- Create: `src/drv16/drv16_entry.asm`
- Create: `src/drv16/nv9x_drv.c`
- Create: `src/drv16/nv9x_drv.def`
- Create: `inf/nv9x.inf`
- Create: `inf/install.bat`
- Create: `tests/test_m1_nvdisplay_and_drv16.c`

**Interfaces:**
- Consumes: `nv9x_gsp_rpc_call`, `nv9x_bo_alloc`, `nv9x_blit_2d`, `nv9x_config_t`.
- Produces:
  - `int nv9x_disp_probe_and_modeset(nv9x_device_t *dev, uint32_t w, uint32_t h, uint32_t bpp, uint32_t refresh_hz);`
  - `int nv9x_disp_set_cursor(nv9x_device_t *dev, int32_t x, int32_t y, const uint32_t *argb64, int visible);`
  - `int nv9x_disp_set_gamma_lut(nv9x_device_t *dev, const nv9x_gamma_lut_t *lut);`
  - `uint32_t nv9x_disp_get_scanline(nv9x_device_t *dev);`
  - Cross-built artifacts: `dist/nv9x/NV9X.VXD` (32-bit LE, VxD ID `0x7D90`), `dist/nv9x/NV9X.DRV` (16-bit NE, `__loadds` exports), `dist/nv9x/NV9X.INF`, `dist/nv9x/INSTALL.BAT`.

- [ ] **Step 1: Write failing test `tests/test_m1_nvdisplay_and_drv16.c`**
  Assert:
  - `2560x1440x32` selects double-buffering (`buffer_count == 2`, total `<= 32 MB`); `3840x2160x32` selects single-buffering (`buffer_count == 1`, scanout + 64×64 ARGB cursor `<= 32 MB`).
  - `8bpp` (`P8`) and packed `24bpp` modes allocate a 32bpp scanout surface and flag GPU CLUT/conversion; `ScaleAllModes=1` preserves physical native panel timing while updating virtual desktop dimensions.
  - `nv9x_disp_set_cursor` targets `0xC67A`; `nv9x_disp_set_gamma_lut` uploads 256×16-bit RGB LUT entries and rejects out-of-range pointer/`NULL`.
  - `nv9x_drv` command wrapper accelerates `PATCOPY` and `SRCCOPY` via `0x902D` and delegates unsupported ROPs to `DIBENG` fallback cleanly.
  - Built `dist/nv9x/NV9X.VXD` begins with `MZ` stub + `LE` header containing DDB device ID `0x7D90` and name `"NV9X    "`; built `dist/nv9x/NV9X.DRV` contains `NE` signature with exports `ENABLE`, `DISABLE`, `BITBLT`, `CONTROL`, `SETCURSOR`, `MOVECURSOR`, `ENUMDFONTS`, `GETDRIVERINFO`.
  - `inf/nv9x.inf` lists all 22 `10DE` PCI IDs, seeds all 6 `HKLM\Software\NV9X\*` keys, and registers `{7D90C001-4E56-3958-9853-454746583031}` -> `%11%\nv9x.cpl` under both `HKR,"shellex\PropertySheetHandlers\NV9XPanels"` and `HKLM,"Software\Microsoft\Windows\CurrentVersion\Controls Folder\Display\shellex\PropertySheetHandlers\NV9XPanels"`.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m1_nvdisplay_and_drv16`
  Expected: FAIL.

- [ ] **Step 3: Implement `nvdisplay.c`, `vxd_entry.asm`, `src/drv16/*`, `inf/nv9x.inf`, `inf/install.bat`, and Open Watcom build targets in `Makefile`/`CMakeLists.txt`**
  Use `wcc386`/`wlink` for `NV9X.VXD` (`format windows vxd`) and `wcc`/`wlink` (`-zu` / `__loadds`, `format windows dll`) for `NV9X.DRV`. Also test `NV9X_IOCTL_MODE_*`, `GET_SCANLINE`, `WAIT_VBLANK`, `CURSOR_SET`, and `SET_GAMMA_LUT` dispatch in `vxd_main.c`.

- [ ] **Step 4: Build Milestone 1 binaries and run test**
  Run: `make m1 && cmake --build build --target test_m1_nvdisplay_and_drv16 && ctest --test-dir build -R test_m1 --output-on-failure`
  Expected: `NV9X.VXD` and `NV9X.DRV` built under `dist/nv9x/`, all `test_m1_*` tests PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add Makefile CMakeLists.txt src/vxd/nvdisplay.c src/vxd/vxd_entry.asm src/vxd/vxd_main.c src/drv16/ inf/ tests/test_m1_nvdisplay_and_drv16.c
  git commit -m "feat(m1): add NVDisplay modeset/gamma/cursor, 16-bit nv9x.drv, LE VxD link, and nv9x.inf"
  ```

---

## Milestone 2 — Minimal 3D Blit Kernel & DOS-in-Win98 Hardware Acceleration

### Task 6: Minimal `AMPERE_B`/`ADA_A` 3D Blit/CLUT Channel & MiniVDD `INT 10h` / VGA / Mode-X Virtualization

**Files:**
- Create: `src/vxd/dos_3d_blit.c`
- Create: `src/vxd/minivdd_vga.c`
- Modify: `src/vxd/vxd_main.c` (hook stage 6/7 MiniVDD registration + `NV9X_IOCTL_DOS_STATE`)
- Create: `tests/test_m2_minivdd_vga.c`

**Interfaces:**
- Consumes: `nv9x_chan_create`, `nv9x_chan_submit`, `nv9x_disp_get_scanline`, `nv9x_config_t`.
- Produces:
  - `int nv9x_dos3d_init(nv9x_device_t *dev);` (allocates minimal `0xC797`/`0xC997` channel + baked pre-assembled SM86/SM89 planar-unswizzle/CLUT/scaler shader pair)
  - `int nv9x_dos3d_present_frame(nv9x_device_t *dev, uint32_t src_w, uint32_t src_h, uint32_t fmt, uint32_t dst_w, uint32_t dst_h);`
  - `int nv9x_minivdd_int10(nv9x_device_t *dev, nv9x_x86_regs_t *r);`
  - `uint8_t nv9x_minivdd_io_in(nv9x_device_t *dev, uint16_t port);`
  - `void nv9x_minivdd_io_out(nv9x_device_t *dev, uint16_t port, uint8_t val);`
  - `int nv9x_minivdd_focus_switch(nv9x_device_t *dev, uint32_t vm_id, int to_dos_fullscreen);`

- [ ] **Step 1: Write failing test `tests/test_m2_minivdd_vga.c`**
  Assert:
  - `INT 10h AH=00h AL=03h` (Text), `AL=13h` (`320x200x256`), and unchained Mode-X (`320x240`, `Sequencer 04h` bit 3 clear) never invoke `ops->real_vbios_int10` (`real_vbios_calls == 0`).
  - Planar 4-plane writes across `A0000h–AFFFFh` and `CRTC 0Ch/0Dh` Start Address change trigger GPU un-swizzle & page flip on the `dos_3d_blit` channel (`0xC797` on `GA102`, `0xC997` on `AD10x`).
  - `DosScaling` (`aspect` / `integer` / `stretch`) computes exact pillarboxed `4:3`, exact integer-multiple, and full-panel viewport rects inside `1920x1080` and `2560x1440` outputs.
  - Port `3DAh` bit 3 follows `NVDisplay` head vblank in `VgaRetraceMode=0` and switches to deterministic `70 Hz` virtual timer ticks in `VgaRetraceMode=1`.
  - `nv9x_minivdd_focus_switch(dev, vm, 0)` restores desktop scanout offset `0x00000000` atomically while preserving the DOS VM's shadow framebuffer in `BAR1` (`0x02000000`).

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m2_minivdd_vga`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/vxd/dos_3d_blit.c`, `src/vxd/minivdd_vga.c`, and wire into `src/vxd/vxd_main.c`**
  Embed tiny static byte arrays for SM86/SM89 SPH header + quad vertex/fragment microcode so Milestone 2 stays completely decoupled from Milestone 3's full shader compiler.

- [ ] **Step 4: Run test to verify it passes**
  Run: `cmake --build build --target test_m2_minivdd_vga && ctest --test-dir build -R test_m2_minivdd_vga --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add src/vxd/dos_3d_blit.c src/vxd/minivdd_vga.c src/vxd/vxd_main.c tests/test_m2_minivdd_vga.c
  git commit -m "feat(m2): add minimal 3D blit/CLUT channel and MiniVDD VGA/Mode-X virtualization"
  ```

---

### Task 7: Synthetic VESA VBE 1.2 / 2.0 / 3.0 Engine (`4F00h–4F0Bh` & `4F0Ah` PM Table)

**Files:**
- Create: `src/vxd/vbe30.c`
- Create: `src/vxd/vbe_pm16.asm`
- Modify: `src/vxd/minivdd_vga.c` (route `AX=4F00h..4F0Bh` to `nv9x_vbe_dispatch`)
- Create: `tests/test_m2_vbe30.c`

**Interfaces:**
- Consumes: `nv9x_device_t`, `nv9x_dos3d_present_frame`, `nv9x_config_t`.
- Produces:
  - `int nv9x_vbe_dispatch(nv9x_device_t *dev, nv9x_x86_regs_t *r);`
  - `extern const uint8_t nv9x_vbe_pm_table_blob[];` / `nv9x_vbe_pm_table_size`

- [ ] **Step 1: Write failing test `tests/test_m2_vbe30.c`**
  Assert:
  - `4F00h` returns `AX=0x004F`, `"VESA"` signature (`"VBE2"` input), version `0x0300`, OEM `"NV9X Virtual VBE 3.0"`, and `TotalMemory == 512` (32 MB in 64 KB blocks, or `128`/`256` when `VbeVramMB` is `8`/`16`).
  - `4F01h` mode list includes `320x200`, `320x240`, `320x400`, `512x384`, `640x400`, `640x480`, `800x600`, `1024x768`, `1280x960`, `1280x1024`, `1600x1200` at 8/15/16/24/32bpp with `PhysBasePtr == bar1_phys + 0x02000000`.
  - `4F02h` with `EnableVbeLfb=0` clears LFB capability bit and fails `D14` requests cleanly while allowing banked mode set.
  - `4F05h` updates the 64 KB `A0000h` sliding bank offset without copying VRAM; `4F06h`/`4F07h` (`BL=02h`/`80h`) configure triple-buffer scanline pitch & scheduled display-start flip; `4F08h`/`4F09h` update 6-bit/8-bit DAC LUT; `4F0Bh` reports native refresh.
  - `4F0Ah` returns a valid 16/32-bit PM interface table with non-zero offsets for `SetWindow`, `SetDisplayStart`, and `SetPrimaryPalette` pointing into assembled machine code in `vbe_pm16.asm`.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m2_vbe30`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/vxd/vbe30.c`, `src/vxd/vbe_pm16.asm`, and wire into `src/vxd/minivdd_vga.c`**
  Pack `VBEInfoBlock` (512 bytes) and `ModeInfoBlock` (256 bytes) with `_Static_assert` checks against exact VBE 3.0 offsets.

- [ ] **Step 4: Run test to verify it passes**
  Run: `cmake --build build --target test_m2_vbe30 && ctest --test-dir build -R test_m2_vbe30 --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add src/vxd/vbe30.c src/vxd/vbe_pm16.asm src/vxd/minivdd_vga.c tests/test_m2_vbe30.c
  git commit -m "feat(m2): add synthetic VESA VBE 1.2/2.0/3.0 engine and 4F0Ah protected-mode table"
  ```

---

### Task 8: DOS VBE/AF 2.0 Hardware-Accelerated 2D Driver (`C:\VBEAF.DRV`)

**Files:**
- Create: `src/dos/vbeaf_hdr.asm`
- Create: `src/dos/vbeaf_drv.c`
- Create: `tests/test_m2_vbeaf.c`

**Interfaces:**
- Consumes: `include/nv9x_abi.h`, `nv9x_blit_2d`, `nv9x_vxd_ioctl`.
- Produces: `dist/nv9x/VBEAF.DRV` (VBE/AF 2.0 flat driver image with entry points `InitDriver`, `SetVideoMode`, `SetBank`, `SetDisplayStart`, `WaitTillIdle`, `DrawScan`, `DrawRect`, `DrawLine`, `BitBlt`, `BitBltSys`, `SrcTransBlt`, `SetCursor`, `MoveCursor`, `SetPaletteData`, `EnableDirectAccess`).

- [ ] **Step 1: Write failing test `tests/test_m2_vbeaf.c`**
  Assert:
  - `dist/nv9x/VBEAF.DRV` header starts with `"VBEAF.DRV"` (12-byte padded signature), `Version == 0x0200`, `TotalMemory <= 32768` KB, and valid non-zero entry-point offsets within image bounds.
  - Calling `DrawRect`, `BitBlt`, `SrcTransBlt`, and `SetCursor` in host test harness emits `0x902D`/`0xC7B5` commands and respects `EnableVbeAf=0` graceful software fallback / unload return.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m2_vbeaf`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/dos/vbeaf_hdr.asm`, `src/dos/vbeaf_drv.c`, and Open Watcom `VBEAF.DRV` build rule in `Makefile`**

- [ ] **Step 4: Build and run test**
  Run: `make m2 && cmake --build build --target test_m2_vbeaf && ctest --test-dir build -R test_m2 --output-on-failure`
  Expected: `dist/nv9x/VBEAF.DRV` generated and all `test_m2_*` tests PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add Makefile src/dos/ tests/test_m2_vbeaf.c
  git commit -m "feat(m2): add VBE/AF 2.0 hardware-accelerated DOS 2D driver"
  ```

---

## Milestone 3 — Native In-Driver DirectDraw 1–7 & Direct3D 3–8.1 HAL w/ Full Hardware T&L

### Task 9: Shared-Arena PE Tool (`tools/makeshared`) & DirectDraw 1–7 HAL (`ddraw_hal.c`)

**Files:**
- Create: `tools/makeshared.c`
- Create: `src/dd32/dd32_shared.h`
- Create: `src/dd32/ddraw_hal.c`
- Create: `tests/test_m3_makeshared_and_ddraw.c`

**Interfaces:**
- Consumes: `include/nv9x_abi.h`, `include/nv9x_config.h`, `nv9x_vxd_ioctl`.
- Produces:
  - Host tool `build/tools/makeshared <pe-file>` (sets `IMAGE_SCN_MEM_SHARED` `0x10000000` on code/data sections, verifies `ImageBase == 0xB0000000`, recomputes PE optional-header checksum).
  - `uintptr_t nv9x_dd32_get_vxd_handle(uint32_t pid);` (per-PID table, never shares raw Win32 handle across PIDs).
  - `void nv9x_ddraw_build_halinfo(nv9x_dd_ctx_t *ctx, nv9x_ddhalinfo_t *out);`
  - `uint32_t nv9x_dd_can_create_surface(...)`, `nv9x_dd_create_surface(...)`, `nv9x_dd_destroy_surface(...)`, `nv9x_dd_lock(...)`, `nv9x_dd_unlock(...)`, `nv9x_dd_blt(...)`, `nv9x_dd_flip(...)`, `nv9x_dd_get_flip_status(...)`, `nv9x_dd_get_scanline(...)`, `nv9x_dd_wait_vblank(...)`, `nv9x_dd_set_gamma_ramp(...)`, `nv9x_dd_update_overlay(...)`.

- [ ] **Step 1: Write failing test `tests/test_m3_makeshared_and_ddraw.c`**
  Assert:
  - `makeshared` sets `IMAGE_SCN_MEM_SHARED` (`0x10000000`) on `.text`/`.data`/`.bss` of a synthetic `0xB0000000` PE32 DLL, rejects non-shared-arena `ImageBase` (`0x10000000`), and produces a valid PE32 checksum matching independent recomputation.
  - **`test_nvdd32_per_pid_handle_table_isolation` (Review Focus #2):** calling `nv9x_dd32_get_vxd_handle(100)` and `nv9x_dd32_get_vxd_handle(200)` opens two distinct handles, closing PID `100` leaves PID `200`'s handle open and functional.
  - **`test_ddraw_vram_cap_never_sets_sign_bit` (Review Focus #3):** on a mocked 24 GB RTX 4090, `dwVidMemTotal` and `dwVidMemFree` equal `cfg.reported_vram_mb * 1024 * 1024` (tested for `64`, `128`, `256`, `512` MB) with bit 31 strictly `0`, while static textures/RTs/Z-buffers still route to High VRAM (`>= 0x10000000`) via `0xC7B5` `Lock`/`Unlock` bounce staging.
  - Primary/Flip surfaces route to `0x04000000`; lockable offscreen 2D surfaces route to `0x08000000`; `Blt` (`COLORFILL`, `SRCCOPY`, `SRCCOLORKEY`, `DSTCOLORKEY`, stretch) emits `0x902D`/`0xC7B5` commands; `UpdateOverlay` emits `0xC67E` window DMA methods.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m3_makeshared_and_ddraw`
  Expected: FAIL.

- [ ] **Step 3: Implement `tools/makeshared.c`, `src/dd32/dd32_shared.h`, and `src/dd32/ddraw_hal.c`**

- [ ] **Step 4: Run test to verify it passes**
  Run: `cmake --build build --target makeshared test_m3_makeshared_and_ddraw && ctest --test-dir build -R test_m3_makeshared_and_ddraw --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt tools/makeshared.c src/dd32/dd32_shared.h src/dd32/ddraw_hal.c tests/test_m3_makeshared_and_ddraw.c
  git commit -m "feat(m3): add makeshared PE tool and native DirectDraw 1-7 HAL"
  ```

---

### Task 10: Driver-Managed Hardware Vertex & Index Buffers w/ Fence-Safe `BAR1` `DISCARD`/`NOOVERWRITE` Ring

**Files:**
- Create: `src/dd32/d3d_vb_ring.c`
- Create: `tests/test_m3_vb_ring.c`

**Interfaces:**
- Consumes: `src/dd32/dd32_shared.h`, `nv9x_bo_alloc`, `nv9x_bo_dma_copy`.
- Produces:
  - `int nv9x_vb_ring_init(nv9x_vb_ring_t *r, uint64_t gpu_va_base, uint32_t size, void *cpu_ptr);`
  - `int nv9x_vb_create(nv9x_dd_ctx_t *ctx, uint32_t size, uint32_t usage, int is_index_buf, nv9x_hw_buf_t **out);`
  - `int nv9x_vb_lock(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf, uint32_t off, uint32_t len, uint32_t flags, void **out_ptr);`
  - `int nv9x_vb_unlock(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf, uint64_t current_fence);`
  - `uint64_t nv9x_vb_bind_gpu_va(const nv9x_hw_buf_t *buf);`

- [ ] **Step 1: Write failing test `tests/test_m3_vb_ring.c`**
  Assert:
  - Static VB/IB (`!DYNAMIC`) allocates in High VRAM (`>= 0x10000000`) and uploads on `Unlock` via `0xC7B5` bounce copy.
  - Dynamic VB/IB `NOOVERWRITE` appends without advancing allocation slice; `DISCARD` renames to a fresh 256-byte-aligned GPU VA inside `0x04000000..0x07FFFFFF` without stalling.
  - **`test_vb_discard_ring_wrap_respects_inflight_fence` (Review Focus #3):** fill ring to `95%` with `fence=10`, mock GPU completed fence at `8`, request `DISCARD` that wraps past offset `0` -> blocks/calls `wait_fence(10)` until GPU completes `>= 10` before handing out offset `0` (asserts wait callback was invoked with exact fence `10`, zero silent overwrite).

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m3_vb_ring`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/dd32/d3d_vb_ring.c`**

- [ ] **Step 4: Run test to verify it passes**
  Run: `cmake --build build --target test_m3_vb_ring && ctest --test-dir build -R test_m3_vb_ring --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add src/dd32/d3d_vb_ring.c tests/test_m3_vb_ring.c
  git commit -m "feat(m3): add hardware VB/IB allocator and fence-safe BAR1 DISCARD/NOOVERWRITE ring"
  ```

---

### Task 11: Embedded IR -> Native 128-Bit `SM86` (`GA102`) / `SM89` (`AD10x`) SASS Compiler & 8 MB Cache

**Files:**
- Create: `src/dd32/sm8x_ir.h`
- Create: `src/dd32/sm8x_frontend.c`
- Create: `src/dd32/sm8x_encode.c`
- Create: `tests/test_m3_sm8x_compiler.c`

**Interfaces:**
- Consumes: `include/nv9x_pci_ids.h` (`sm_arch`: `0x86` or `0x89`).
- Produces:
  - `int sm8x_compile_d3d_ff(const nv9x_d3d_ff_key_t *key, uint8_t sm_arch, nv9x_shader_bin_t *out);`
  - `int sm8x_compile_d3d_vs_bytecode(const uint32_t *tokens, uint32_t count, uint8_t sm_arch, nv9x_shader_bin_t *out);`
  - `int sm8x_compile_d3d_ps_bytecode(const uint32_t *tokens, uint32_t count, uint8_t sm_arch, nv9x_shader_bin_t *out);`
  - `int sm8x_compile_glide_combine(const nv9x_glide_comb_key_t *key, uint8_t sm_arch, nv9x_shader_bin_t *out);`
  - `int sm8x_compile_pvr_shade(const nv9x_pvr_shade_key_t *key, uint8_t sm_arch, nv9x_shader_bin_t *out);`
  - `const nv9x_shader_bin_t *sm8x_cache_lookup_or_insert(nv9x_shader_cache_t *c, uint64_t key_hash, const nv9x_shader_bin_t *compiled);`

- [ ] **Step 1: Write failing test `tests/test_m3_sm8x_compiler.c`**
  Assert:
  - Every emitted binary starts with an 80-byte Volta/Ampere/Ada SPH header (`SPH_TYPE_1` / `SPH_TYPE_2`), followed by 16-byte-aligned 128-bit instruction words ending with `EXIT` opcode (`0x94D` family bits per MIT Mesa NAK encoding docs) and `num_gprs <= 32`.
  - Both `SM86` (`GA102`) and `SM89` (`AD10x`) emit structurally valid encodings distinguishing header arch flags.
  - Fixed-function T&L key with **8 active lights**, **4-bone/256-matrix indexed skinning** (`XYZB5 | LASTBETA_UBYTE4`), **`TEXGEN_SPHEREMAP`**, **6 user clip planes**, and **8 `TSS` combiner stages** compiles cleanly without spilling beyond 32 GPRs.
  - DX8 `vs.1.1` sample using `c0..c95` and relative `a0.x` addressing compiles cleanly; invalid shader token `0x0000FFFF` returns `-ENOTSUP` (allowing stock DX8 runtime graceful error).
  - DX8 `ps.1.4` sample (`texld`, `texkill`, `cmp`, `dp3`) compiles cleanly.
  - Glide Dual-TMU combine key (`TMU1 -> TMU0 -> Color/Alpha`) and PowerVR PCX2 intensity-Gouraud vs `FullRGBGouraud` keys compile to distinct binaries.
  - Inserting shaders past `8 MB` (`8 * 1024 * 1024`) evicts least-recently-used entries cleanly and keeps total cached bytes `<= 8 MB`.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m3_sm8x_compiler`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/dd32/sm8x_ir.h`, `src/dd32/sm8x_frontend.c`, and `src/dd32/sm8x_encode.c`**
  Document exact MIT Mesa `nvc0`/NAK bitfield references in comments; implement compact SSA-free IR (`mov`, `add`, `mul`, `mad`, `dp3`, `dp4`, `rcp`, `rsq`, `max`, `min`, `cmp`, `tex`, `texcoord`, `texkill`, `texbem`, `a0.x` rel-load), deterministic DCE/constant-fold, bounded register allocator, and 8 MB LRU cache.

- [ ] **Step 4: Run test to verify it passes**
  Run: `cmake --build build --target test_m3_sm8x_compiler && ctest --test-dir build -R test_m3_sm8x_compiler --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add src/dd32/sm8x_ir.h src/dd32/sm8x_frontend.c src/dd32/sm8x_encode.c tests/test_m3_sm8x_compiler.c
  git commit -m "feat(m3): add zero-dependency IR to SM86/SM89 SASS compiler and 8MB shader cache"
  ```

---

### Task 12: Direct3D 3–8.1 `Execute` & `DrawPrimitives2` HAL w/ Full Hardware T&L (`nvdd32.dll`)

**Files:**
- Create: `src/dd32/d3d_hal_dp2.c`
- Create: `src/dd32/nvdd32.def`
- Create: `tests/test_m3_d3d_tnl_dp2.c`

**Interfaces:**
- Consumes: `src/dd32/ddraw_hal.c`, `src/dd32/d3d_vb_ring.c`, `src/dd32/sm8x_ir.h`, `nv9x_chan_submit`.
- Produces:
  - `void nv9x_d3d_fill_caps(const nv9x_dd_ctx_t *ctx, nv9x_d3d_caps_t *out);`
  - `uint32_t nv9x_d3d_context_create(...)`, `nv9x_d3d_context_destroy(...)`, `nv9x_d3d_validate_tss(...)`, `nv9x_d3d_execute_dx3(...)`, `nv9x_d3d_draw_primitives2(...)`.
  - Cross-built artifact: `dist/nv9x/NVDD32.DLL` (`ImageBase == 0xB0000000`, post-processed by `tools/makeshared`).

- [ ] **Step 1: Write failing test `tests/test_m3_d3d_tnl_dp2.c`**
  Assert:
  - `nv9x_d3d_fill_caps` sets `HWTRANSFORMANDLIGHT | DRAWPRIMITIVES2EX | HWVERTEXBUFFER | HWINDEXBUFFER | PUREDEVICE`, `dwMaxActiveLights == 8`, `wMaxUserClipPlanes == 6`, `wMaxVertexBlendMatrices == 4`, `dwMaxVertexBlendMatrixIndex == 255`, `dwMaxStreams == 16`, `dwVertexShaderVersion == 0xFFFE0101`, `dwPixelShaderVersion == 0xFFFF0104`, `dwMaxVertexShaderConst == 96`, guard-band `[-1e8f, +1e8f]`, and clears `HWTRANSFORMANDLIGHT`/`PUREDEVICE` when `cfg.enable_hw_tnl == 0`.
  - `DP2` stream containing `VIEWPORTINFO`, `SETTRANSFORM`, `CREATELIGHT`, `SETLIGHT`, `SETMATERIAL`, `SETCLIPPLANE`, `STATESET`, `CREATEVERTEXSHADER`, `SETVERTEXSHADER`, `SETSTREAMSOURCE`, `SETINDICES`, `INDEXEDTRIANGLELIST2` (plus legacy DX3 `Execute` buffer and mixed `XYZRHW` HUD draw) emits valid `0xC797` (`GA102`) / `0xC997` (`AD10x`) pushbuffers and TIC/TSC descriptors.
  - Waiting on surface `A` (`last_fence = 4`) does **not** stall waiting for surface `B` (`last_fence = 9`).
  - Built `dist/nv9x/NVDD32.DLL` has `ImageBase == 0xB0000000`, `IMAGE_SCN_MEM_SHARED` set on `.text`/`.data`, valid PE checksum, exports `HAL_Init` / `GetDriverInfo`, and contains zero references to `wined3d` or `d3d8.dll` imports.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m3_d3d_tnl_dp2`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/dd32/d3d_hal_dp2.c`, `src/dd32/nvdd32.def`, and `nvdd32.dll` + `makeshared` post-build step in `CMakeLists.txt`/`Makefile`**

- [ ] **Step 4: Build Milestone 3 and run test**
  Run: `make m3 && cmake --build build --target test_m3_d3d_tnl_dp2 && ctest --test-dir build -R test_m3 --output-on-failure`
  Expected: `dist/nv9x/NVDD32.DLL` produced and all `test_m3_*` tests PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt Makefile src/dd32/d3d_hal_dp2.c src/dd32/nvdd32.def tests/test_m3_d3d_tnl_dp2.c
  git commit -m "feat(m3): add native Direct3D 3-8.1 DP2/Execute HAL with Hardware T&L (nvdd32.dll)"
  ```

---

## Milestone 4 — Glide, PowerVR, OpenGL ICD, `nv9x.cpl`, & Package Integrity Gate

### Task 13: Authentic Dual-TMU Voodoo2 Glide 2.x (`GLIDE2X.DLL`, `GLIDE2X.OVL`) & Glide 3.0 (`GLIDE3X.DLL`)

**Files:**
- Create: `src/glide/glide_core.h`
- Create: `src/glide/glide_core.c`
- Create: `src/glide/glide2x_win32.c`
- Create: `src/glide/glide3x_win32.c`
- Create: `src/glide/glide2x_dos.c`
- Create: `src/glide/glide2x.def`
- Create: `src/glide/glide3x.def`
- Create: `tests/test_m4_glide.c`

**Interfaces:**
- Consumes: `src/dd32/sm8x_ir.h` (`sm8x_compile_glide_combine`), `nv9x_vxd_ioctl`, `nv9x_config_t`.
- Produces:
  - `void nv9x_glide2x_transform_xy(const nv9x_config_t *cfg, float in_x, float in_y, float *out_x, float *out_y);`
  - Shared `nv9x_glide_ctx_t` encoder driving `GLIDE2X.DLL` (Dual-TMU `SST-2`, 4 MB FB + 2×4 MB TMU, or Voodoo1 single-TMU via `BoardType`), `GLIDE3X.DLL` (`grVertexLayout`, `grDrawVertexArray`, native float guard-band), and `GLIDE2X.OVL` (Watcom 32-bit DPMI ABI for `DOS/4GW`, `DOS/32A`, `PMODE/W`, `CauseWay`).
  - Cross-built artifacts: `dist/nv9x/GLIDE2X.DLL`, `dist/nv9x/GLIDE3X.DLL`, `dist/nv9x/GLIDE2X.OVL`.

- [ ] **Step 1: Write failing test `tests/test_m4_glide.c`**
  Assert:
  - **`test_glide2x_selective_snap_bias_and_negative_guardband_coords` (Review Focus #4):**
    - Biased integer HUD vertex `12582912.0f + 100.0f` (`3 << 18`) strips bias, snaps to `S12.4`, shifts `+0.5f` -> `100.5f`.
    - Biased fractional vertex `12582912.0f + 100.0625f` (`1/16`) -> `100.5625f`.
    - Unbiased negative guard-band 3D vertex `(-0.25f, -12.5f)` is NOT bias-stripped and transforms to `(0.25f, -12.0f)`.
    - With `Voodoo2PixelCenterFix=0`, `+0.5f` shift is omitted; with `StripSnapBias=0`, bias stripping is disabled.
  - Dual-TMU `grTexCombine` (`GR_TMU1 -> GR_TMU0 -> grColorCombine`) emits a single-pass shader pushbuffer; `BoardType=1` reports 1 TMU (Voodoo1).
  - `grLfbLock` write -> readback staging across `BAR1` preserves `RGB565`, `ARGB1555`, and `Z16` values bit-for-bit.
  - `GLIDE3X.DLL` `grVertexLayout` + `grDrawVertexArray` skips `3 << 18` bias stripping and passes float guard-band coords directly.
  - Verify PE exports on `dist/nv9x/GLIDE2X.DLL` / `GLIDE3X.DLL` and valid Watcom 32-bit `GLIDE2X.OVL` build output.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m4_glide`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/glide/*` and build rules in `CMakeLists.txt`/`Makefile`**
  Check `fabsf(v) >= 8388608.0f && fabsf(v) <= 16777216.0f` (`[2^23, 2^24]`) before subtracting `12582912.0f` (`3 << 18`), quantize via `lrintf(x * 16.0f) * (1.0f / 16.0f)`, then add `+0.5f`.

- [ ] **Step 4: Build and run test**
  Run: `make glide && cmake --build build --target test_m4_glide && ctest --test-dir build -R test_m4_glide --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt Makefile src/glide/ tests/test_m4_glide.c
  git commit -m "feat(m4): add Dual-TMU Voodoo2 Glide 2.x (DLL/OVL) and Glide 3.0 drivers"
  ```

---

### Task 14: PowerVR Series 1 (`PCX1`/`PCX2`) `SGL.DLL` (142 Alphabetical Ordinals) & `SGLHW.INI`

**Files:**
- Create: `src/pvr/sgl_exports.def`
- Create: `src/pvr/sgl_ini.c`
- Create: `src/pvr/sgl_frontend.c`
- Create: `src/pvr/sgl_nv9x_backend.c`
- Create: `tests/test_m4_powervr_sgl.c`

**Interfaces:**
- Consumes: `src/dd32/sm8x_ir.h` (`sm8x_compile_pvr_shade`), `nv9x_config_format_sglhw_ini`, `nv9x_vxd_ioctl`.
- Produces:
  - `dist/nv9x/SGL.DLL` exporting all **142 public `API_FN` functions** from MIT `powervr-graphics/PowerVR-Series1` `Source/sgl.h` (excluding private `_BUILDING_SGL_`-only `SglSetGlobal`) at exact alphabetical ordinals `@1 ConvertBMPtoSGL` .. `@142 sgltri_triangles`.
  - `dist/nv9x/SGLHW.INI` (`[Default]`, `SW_XRegionSize=32`, `SW_YRegionSize=32`).
  - `int nv9x_pvr_submit_frame(nv9x_pvr_ctx_t *ctx);` (ordered opaque -> punch-through -> translucent passes, `D32FS8` `0..1` `fInvW`, two-sided stencil for `sgltri_shadow`/`sgltri_lightvol`).

- [ ] **Step 1: Write failing test `tests/test_m4_powervr_sgl.c`**
  Assert:
  - Inspect `dist/nv9x/SGL.DLL` PE export directory: count `== 142`, ordinal range `@1..@142`, strictly alphabetical case-sensitive ordering matching Matrox m3D `4.1.1.5` public `Source/sgl.h` list (including `ConvertBMPtoSGL`, `sgl_create_texture`, `sgl_get_ini_int`, `sgl_set_texture_extended`, `sgl_use_address_mode`, `sgl_use_ddraw_mode`, `sgltri_lightvol`, `sgltri_quads`, `sgltri_shadow`, `sgltri_sprites`, `sgltri_triangles`).
  - With missing/empty `sglhw.ini`, `sgl_get_ini_int(&val, 0, "Default", "SW_XRegionSize")` returns `32` (never `0`, preventing *POD 2.0* divide-by-zero).
  - `nv9x_pvr_submit_frame` emits `D32FS8` depth format, orders opaque -> punch-through -> translucent draw lists, emits hardware two-sided stencil ops for `sgltri_shadow`/`sgltri_lightvol`, defaults to PCX2 single-hue intensity-Gouraud (`FullRGBGouraud=0`), binds zero-copy DDraw surface in `sgl_use_ddraw_mode`, and emits `0xC7B5` readback in `sgl_use_address_mode`.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m4_powervr_sgl`
  Expected: FAIL.

- [ ] **Step 3: Populate `src/pvr/sgl_exports.def` from MIT `PowerVR-Series1` `Source/sgl.h`, implement `sgl_ini.c`, `sgl_frontend.c`, `sgl_nv9x_backend.c`, and generate `dist/nv9x/SGLHW.INI`**
  Verify exact alphabetical sort order in Python while generating `sgl_exports.def` so ordinals `@1..@142` match exactly (note: exclude internal `_BUILDING_SGL_` `SglSetGlobal` so count is 142).

- [ ] **Step 4: Build and run test**
  Run: `make pvr && cmake --build build --target test_m4_powervr_sgl && ctest --test-dir build -R test_m4_powervr_sgl --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt Makefile src/pvr/ tests/test_m4_powervr_sgl.c
  git commit -m "feat(m4): add PowerVR Series 1 SGL.DLL (142 alphabetical exports) and SGLHW.INI"
  ```

---

### Task 15: OpenGL 1.5 / 2.1 WGL ICD (`nvgl9x.dll`), Mesa `24.3.x` `nvc0` Winsys Bridge, & 4 KB Extension Limiter

**Files:**
- Create: `src/gl/nvgl9x_winsys.h`
- Create: `src/gl/nvgl9x_winsys.c`
- Create: `src/gl/nvgl9x_icd.c`
- Create: `src/gl/nvgl9x.def`
- Create: `scripts/build_mesa_nvc0.sh`
- Create: `tests/test_m4_opengl_icd.c`

**Interfaces:**
- Consumes: `include/nv9x_abi.h`, `include/nv9x_config.h`, `nv9x_vxd_ioctl`.
- Produces:
  - `nv9x_gl_winsys_bo_new(...)`, `nv9x_gl_winsys_bo_map(...)`, `nv9x_gl_winsys_pushbuf_submit(...)`, `nv9x_gl_format_extensions(const char *full_ext, int limit_4kb, char *out, size_t out_cap)`.
  - `dist/nv9x/NVGL9X.DLL` exporting `DrvCreateContext`, `DrvCreateLayerContext`, `DrvDeleteContext`, `DrvSetContext`, `DrvReleaseContext`, `DrvCopyContext`, `DrvShareLists`, `DrvSetPixelFormat`, `DrvDescribePixelFormat`, `DrvSwapBuffers`, `DrvGetProcAddress`, `DrvValidateVersion`.
  - `scripts/build_mesa_nvc0.sh` documenting/automating the Mesa `24.3.x` `nvc0` (`0x170` Ampere + `0x190` Ada, C/C++ only, `-Dvulkan-drivers= -Dgallium-drivers=nouveau -Dllvm=disabled`) Meson cross-build against `nv9x_gl_winsys`.

- [ ] **Step 1: Write failing test `tests/test_m4_opengl_icd.c`**
  Assert:
  - **`test_gl_extension_string_limiter_truncates_on_token_boundary_under_4096` (Review Focus #5):** feeding a 9000-byte space-separated extension string with `limit_4kb = 1` returns length `< 4096`, does NOT split an extension token mid-name (char after cut in source is `' '` or `'\0'`), and keeps core Win98 extensions (`GL_ARB_multitexture`, `GL_EXT_texture_compression_s3tc`) at the front. With `limit_4kb = 0`, returns the full string.
  - `MaxGlVersion` clamps reported `GL_VERSION` string to `"1.5"` / `"2.1"` / full Mesa string per `cfg.max_gl_version`.
  - `nv9x_gl_winsys_bo_new` and `nv9x_gl_winsys_pushbuf_submit` route BO allocations and GPFIFO batches cleanly to `0xC797` (`GA102`) / `0xC997` (`AD10x`).
  - PE export directory of `dist/nv9x/NVGL9X.DLL` contains all 12 required `Drv*` ICD entry points; `DrvSwapBuffers` emits `0xC7B5` present copy.

- [ ] **Step 2: Run test to verify it fails**
  Run: `cmake --build build --target test_m4_opengl_icd`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/gl/*`, `scripts/build_mesa_nvc0.sh`, and build rules in `CMakeLists.txt`/`Makefile`**

- [ ] **Step 4: Build and run test**
  Run: `make gl && cmake --build build --target test_m4_opengl_icd && ctest --test-dir build -R test_m4_opengl_icd --output-on-failure`
  Expected: PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt Makefile src/gl/ scripts/build_mesa_nvc0.sh tests/test_m4_opengl_icd.c
  git commit -m "feat(m4): add OpenGL 1.5/2.1 WGL ICD, Mesa nvc0 winsys bridge, and 4KB extension limiter"
  ```

---

### Task 16: Unified Windows 98 Control Panel Applet & Display Properties Extension (`nv9x.cpl`), Package Gate, & Hardware Matrix

**Files:**
- Create: `src/cpl/nv9x_cpl.h`
- Create: `src/cpl/nv9x_cpl.rc`
- Create: `src/cpl/nv9x_cpl_main.c`
- Create: `src/cpl/nv9x_cpl_pages.c`
- Create: `src/cpl/nv9x_cpl.def`
- Create: `docs/HARDWARE_TEST_MATRIX.md`
- Create: `tests/test_m4_cpl.c`
- Create: `tests/test_package_integrity.py`

**Interfaces:**
- Consumes: `include/nv9x_abi.h`, `include/nv9x_config.h`, `nv9x_config_format_sglhw_ini`, `nv9x_vxd_ioctl`.
- Produces:
  - `dist/nv9x/NV9X.CPL` (32-bit PE `.cpl` + COM DLL) exporting:
    - `LONG CALLBACK CPlApplet(HWND hwndCPl, UINT uMsg, LPARAM lParam1, LPARAM lParam2);`
    - `HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv);`
    - `HRESULT STDAPICALLTYPE DllCanUnloadNow(void);`
    - `HRESULT STDAPICALLTYPE DllRegisterServer(void);`
    - `HRESULT STDAPICALLTYPE DllUnregisterServer(void);`
    - `void CALLBACK Nv9xOpenControlPanel(HWND hwnd, HINSTANCE hinst, LPSTR cmdline, int show);`
  - Pure C page builder: `int nv9x_cpl_build_pages(nv9x_cpl_sheet_t *sheet, uint32_t max_pages);` (shared identically by `CPlApplet` modal `PropertySheetA` and `IShellPropSheetExt::AddPages`).
  - Complete `dist/nv9x/` installable bundle and `docs/HARDWARE_TEST_MATRIX.md`.

- [ ] **Step 1: Write failing tests `tests/test_m4_cpl.c` and `tests/test_package_integrity.py`**
  Assert:
  - **`test_cpl_applet_inquire_and_startwparms_tab_select` (Review Focus #5):**
    - `CPL_INIT` returns `1`; `CPL_GETCOUNT` returns `1`.
    - `CPL_INQUIRE` / `CPL_NEWINQUIRE` returns valid icon resource ID, name `"NV9X Graphics"`, and info tip containing `"RTX 3080"`.
    - `CPL_STARTWPARMS` with `"3"` and `"3dfx"` resolves `initial_tab == 3`; `"DOS"` resolves `5`; `"PowerVR"` resolves `4`; `"OpenGL"` resolves `2`; `"Direct3D"` resolves `1`; `""` resolves `0` (`NV9X`).
    - `CPL_STOP` and `CPL_EXIT` release resources cleanly.
  - **`test_cpl_dual_shellex_deduplicates_six_pages` (Review Focus #5):**
    - Calling `IShellPropSheetExt::AddPages` twice with the same sheet context (simulating Win98 `desk.cpl` enumerating both `HKR\shellex\PropertySheetHandlers` and `Controls Folder\Display\shellex\PropertySheetHandlers`) registers **exact count `6` pages** in order: `"NV9X"`, `"Direct3D"`, `"OpenGL"`, `"3dfx"`, `"PowerVR"`, `"DOS"`.
    - When `\\.\NV9X.VXD` is absent (Standard VGA mode), `AddPages` registers `0` pages inside `desk.cpl`, while `CPlApplet` sets `offline_banner == 1`.
  - Round-trip every control on all 6 tabs into `HKLM\Software\NV9X\*` (`Display`, `Direct3D`, `OpenGL`, `Glide`, `PowerVR`, `DOS`), verify `PowerVR` tile size `64x32` updates formatted `SGLHW.INI`, verify *Restore Defaults* restores spec defaults per tab, and verify *Apply* dispatches `NV9X_IOCTL_SET_GAMMA_LUT` + `NV9X_IOCTL_RELOAD_CONFIG` bumping `config_gen`.
  - `test_package_integrity.py`: verifies every file referenced in `inf/nv9x.inf` (`NV9X.VXD`, `NV9X.DRV`, `NVDD32.DLL`, `NVGL9X.DLL`, `SGL.DLL`, `SGLHW.INI`, `VBEAF.DRV`, `GLIDE2X.OVL`, `GLIDE2X.DLL`, `GLIDE3X.DLL`, `NV9X.CPL`, `NV9X.INF`, `INSTALL.BAT`) exists in `dist/nv9x/`, checks PE/NE/LE signatures, verifies `NV9X.CPL` exports all 6 entry points above, verifies `nv9x.inf` registers `%11%\nv9x.cpl` under both `PropertySheetHandlers` keys, and asserts `git ls-files` contains zero `*.bin` firmware blobs.

- [ ] **Step 2: Run tests to verify they fail**
  Run: `cmake --build build --target test_m4_cpl && python3 -m unittest tests/test_package_integrity.py`
  Expected: FAIL.

- [ ] **Step 3: Implement `src/cpl/*`, finalize `make all` staging into `dist/nv9x/`, and write `docs/HARDWARE_TEST_MATRIX.md`**
  Embed a minimal programmatic 32×32/16×16 GPU `.ico` asset generated during build (or static resource) and Win32 dialog templates for all 6 tabs in `src/cpl/nv9x_cpl.rc` using `windres` (zero MFC/ATL). Keep `docs/HARDWARE_TEST_MATRIX.md` covering BIOS CSM/`Above 4G Off`/`ReBAR Off`, `BringupStage=1..7`, `C:\NV9XBOOT.LOG`, Control Panel `"NV9X Graphics"` + `desk.cpl` Advanced 6-tab checks, `dxdiag`, 3DMark 2000/2001 SE Hardware T&L, DOS VBE/VBEAF/Glide, Win98 Voodoo2 Glide 2.x alignment titles, Glide 3.0, PowerVR SGL (*Unreal*, *POD 2.0*, *MDK*), and Quake 2/3 OpenGL.

- [ ] **Step 4: Build full release bundle and run entire offline test suite**
  Run: `make all && ctest --test-dir build --output-on-failure && python3 -m unittest discover -s tests -p "test_*.py" -v`
  Expected: All C and Python tests PASS across Milestones 1–4, `dist/nv9x/` contains all 13 artifacts (plus `extract_gsp_firmware.py` instructions for `GSPGA10X.BIN`).

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt Makefile src/cpl/ docs/HARDWARE_TEST_MATRIX.md tests/test_m4_cpl.c tests/test_package_integrity.py
  git commit -m "feat(m4): add unified nv9x.cpl Control Panel applet/extension, hardware test matrix, and package gate"
  ```

---

## Self-Review Check (Completed)
- **Spec coverage:** §4 PCI IDs/classes (Task 1), §5.1–5.5 BAR/PAT/radix3/shared-arena (Tasks 2–4, 9), §7.2 VxD/RPC/WarmDosUnload (Tasks 2–5), §7.3 `nv9x.drv` (Task 5), §7.4 MiniVDD/VGA/Mode-X/VBE/VBEAF/Glide (Tasks 6–8, 13), §7.5 DDraw + D3D 3–8.1 Hardware T&L + SM86/SM89 (Tasks 9–12), §7.6 OpenGL ICD (Task 15), §7.7 PowerVR `SGL.DLL` 142 exports (Task 14), §7.8 unified `nv9x.cpl` (`CPlApplet` + `IShellPropSheetExt`, 6 tabs) (Task 16), §8 tests & hardware checklist (Tasks 1–16). Zero gaps.
- **Step scan:** Every task has concrete file paths, exact `Consumes`/`Produces` interfaces, failing test assertions, verify commands, and commit steps. No vague placeholders.
- **Type consistency:** `nv9x_device_t`, `nv9x_config_t`, `nv9x_gamma_lut_t`, `NV9X_IOCTL_RELOAD_CONFIG`, `NV9X_IOCTL_SET_GAMMA_LUT`, `nv9x.cpl` CLSID `{7D90C001-4E56-3958-9853-454746583031}`, `0xC7B5` CE, `0xC797`/`0xC997` 3D classes match consistently across Tasks 1–16.
- **Review Focus:** All 5 high-risk failure modes are explicitly pinned to named tests in Tasks 3, 4, 9, 10, 13, 15, and 16.
