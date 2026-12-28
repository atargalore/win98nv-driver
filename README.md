# NV9X — Windows 98 SE Graphics Driver Stack for NVIDIA GeForce RTX 30-Series & RTX 40-Series

An MIT-licensed, hardware-accelerated **Windows 98 SE (`4.10.2222A`)** graphics driver stack targeting consumer **NVIDIA GeForce RTX 30-series (`GA102`–`GA107`, desktop & laptop)** and **RTX 40-series (`AD102`–`AD107`, desktop & laptop, including SUPER and Max-Q SKUs)**. Built on published MIT-licensed open-source NVIDIA interfaces (`drm/nouveau` GSP-RM `r570`, `NVIDIA/open-gpu-kernel-modules` `570.x` headers, Mesa `nvc0`/NAK encoding docs, and Imagination `powervr-graphics/PowerVR-Series1`).

> **Status (`v1.0.0.1` — offline-verified):** All 13 driver binaries cross-compile cleanly on Linux with Open Watcom v2, NASM, and MinGW-w64 i686, and pass `16/16` CTest host/mock suites + `11/11` Python integrity tests. No physical Windows 98 SE + RTX hardware test pass has been run yet — see [`docs/HARDWARE_TEST_MATRIX.md`](docs/HARDWARE_TEST_MATRIX.md) for bare-metal bring-up checklists and the remaining live-hardware items.

## Download Prebuilt Release

- **GitHub Release:** [v1.0.0.1](https://github.com/atargalore/win98nv-driver/releases/tag/v1.0.0.1)
- **Archive (`629K`, Win98-compatible Deflate ZIP):** [`nv9x-win98se-v1.0.0.1.zip`](https://github.com/atargalore/win98nv-driver/raw/release-binaries/nv9x-win98se-v1.0.0.1.zip) ([SHA-256](https://github.com/atargalore/win98nv-driver/raw/release-binaries/nv9x-win98se-v1.0.0.1.zip.sha256): `b67a75115b490eaea1a4c446401ff5b5fb608e8e81b657362f1c619df11ef35a`)

## Architecture & Included Deliverables (`dist/nv9x/`)

All 13 release files are bound together by a single frozen Ring-0 ABI (`include/nv9x_abi.h`, private VxD ID `0x7D90`) and unified `HKLM\Software\NV9X\*` registry configuration (`include/nv9x_config.h`).

| Subsystem | Artifact(s) | Summary |
|---|---|---|
| **Ring-0 VxD & Display** | `NV9X.VXD` | 32-bit LE Ring-0 VxD (`0x7D90`, zero x87 FP ops, `<= 512 B` stack frames): `< 4 GB` `BAR0`/`BAR1` guard, `IA32_CR_PAT` Write-Combining, 4 KB `PAGEFIXED` `radix3` scatter-gather `GSPGA10X.BIN` loader (`r570` GSP-RM RPC), `FWSEC-FRTS` WPR2 setup, fixed 256 MB `BAR1` 4-partition + High-VRAM buddy allocator, `NVDisplay` modeset/cursor/gamma LUT, 1500 ms `WarmDosUnload` watchdog, `BringupStage=1..7` fail-closed gate, and `C:\NV9XBOOT.LOG` + COM1 mirror. |
| **16-bit GDI Desktop** | `NV9X.DRV` | 16-bit NE display driver (`__loadds`) with `FERMI_TWOD_A` (`0x902D`) / `AMPERE_DMA_COPY_B` (`0xC7B5`) 2D acceleration, `DIBENG` fallback, hardware cursor, and `GetDriverInfo` thunking. |
| **DOS-in-Win98 Acceleration** | `NV9X.VXD` (`*vdd`), `VBEAF.DRV`, `GLIDE2X.OVL` | Virtualized VGA Text / Mode 13h / unchained Mode-X 4-plane dirty tracking & scaling (zero post-GSP GPU VBIOS `INT 10h` calls), synthetic VESA VBE 1.2/2.0/3.0 (`4F00h–4F0Bh` + `4F0Ah` PM table, `<= 32 MB` reported VRAM cap), DOS VBE/AF 2.0 2D accelerator (`VBEAF.DRV`), and Watcom 32-bit DPMI DOS Glide 2.x (`GLIDE2X.OVL`). |
| **DirectDraw 1–7 & Direct3D 3–8.1** | `NVDD32.DLL` | Native in-driver HAL against stock Microsoft DX8.1 runtime DLLs (**zero WineD3D shims**), linked at `0xB0000000` with only `.text` and `.nvshrd` marked `IMAGE_SCN_MEM_SHARED` (keeping MinGW CRT `.data`/`.bss` private per-process). Includes signed-32-bit-safe `DDCAPS` VRAM cap, `0xC67E` YUV overlay, fence-safe `BAR1` `DISCARD`/`NOOVERWRITE` VB/IB ring, **full GPU Hardware T&L** (8 lights, 4-weight/256-matrix skinning, `SPHEREMAP`, 6 user clip planes, `vs.1.0`/`1.1`, `ps.1.1–1.4`), and a portable C99 IR → 128-bit `SM86`/`SM89` SASS compiler + 8 MB LRU cache. |
| **3dfx Glide 2.x & 3.0** | `GLIDE2X.DLL`, `GLIDE3X.DLL` | Authentic Dual-TMU Voodoo2 (`SST-2`, default `BoardType=0`; Voodoo1 via `BoardType=1`) Win98 Glide 2.x with selective positive-only snap-bias stripping (`3<<18` & `3<<22` windows, preserving negative guard-band coordinates), `S12.4` snapping, and `+0.5f` pixel-center fix preventing Voodoo3-style HUD/tile seams, plus `grLfbLock`, `P8`/`YIQ` NCC/fog LUTs, and direct Win98 Glide 3.0. |
| **PowerVR Series 1 (`PCX1`/`PCX2`)** | `SGL.DLL`, `SGLHW.INI` | Exports all **142** alphabetical Matrox m3D `4.1.1.5` ordinals (`@1 ConvertBMPtoSGL` .. `@142 sgltri_triangles`), `32x32` default `SGLHW.INI` fallback, `D32FS8` `fInvW` reversed-Z depth, two-sided stencil shadows/light volumes, opaque → punch-through → translucent → shadow pass order, PCX2 single-hue intensity-Gouraud, and zero-copy DDraw presentation. |
| **OpenGL 1.5 / 2.1 WGL ICD** | `NVGL9X.DLL` | Standalone offline WGL ICD exporting all 12 required `Drv*` entry points over `nv9x_gl_winsys` (`0xC797`/`0xC997`), `MaxGlVersion` clamp, `WGL_EXT_swap_control`, and `< 4096`-byte whitespace-token-boundary `GL_EXTENSIONS` limiter (plus `scripts/build_mesa_nvc0.sh` for linking against Mesa `24.3.x` `nvc0`). |
| **Control Panel & Display Properties** | `NV9X.CPL` | Dual-entry 32-bit PE `.cpl` + COM `IShellPropSheetExt` (`{7D90C001-4E56-3958-9853-454746583031}`) appearing both in the regular Windows 98 Control Panel (**"NV9X Graphics"**, with `CPL_STARTWPARMS` tab jump) and under right-click Desktop → *Properties* → *Settings* → *Advanced...* with 6 deduplicated tabs (**`NV9X`**, **`Direct3D`**, **`OpenGL`**, **`3dfx`**, **`PowerVR`**, **`DOS`**), Safe-Mode/VGA handling, `SGLHW.INI` sync, *Restore Defaults*, and live *Apply*. |
| **Installer** | `NV9X.INF`, `INSTALL.BAT` | Windows 98 SE INF installer copying all 13 files, seeding `HKLM\Software\NV9X\*`, and registering `nv9x.cpl` under both `PropertySheetHandlers` keys. |

## Supported GPUs (`VEN_10DE`, 85 PCI IDs — 49 Desktop + 36 Laptop)

| Family | Arch / 3D Class | Desktop IDs | Laptop / Max-Q (`+0x40`) IDs |
|---|---|---|---|
| **Ampere `GA102`** (`8`) | `SM86` / `0xC797` | `2203` RTX 3090 Ti · `2204` RTX 3090 · `2205` RTX 3080 Ti 20GB · `2206` RTX 3080 10GB · `2207` RTX 3070 Ti GA102 · `2208` RTX 3080 Ti · `220A` RTX 3080 12GB · `2216` RTX 3080 LHR | — |
| **Ampere `GA103`/`GA103M`** (`3`) | `SM86` / `0xC797` | `2414` RTX 3060 Ti GA103 | `2420`/`2460` RTX 3080 Ti Laptop |
| **Ampere `GA104`/`GA104M`** (`18`) | `SM86` / `0xC797` | `2482` RTX 3070 Ti · `2484` RTX 3070 · `2486` RTX 3060 Ti · `2487` RTX 3060 GA104 · `2488` RTX 3070 LHR · `2489` RTX 3060 Ti LHR · `248C` RTX 3070 Ti · `248D` RTX 3070 · `248E` RTX 3060 Ti · `24C7` RTX 3060 8GB · `24C8` RTX 3070 GDDR6X · `24C9` RTX 3060 Ti GDDR6X | `249C`/`24DC` RTX 3080 Laptop · `249D`/`24DD` RTX 3070 Laptop · `24A0`/`24E0` RTX 3070 Ti Laptop |
| **Ampere `GA106`/`GA106M`** (`13`) | `SM86` / `0xC797` | `2501`/`2503`/`2504`/`2509`/`2544` RTX 3060 · `2507` RTX 3050 · `2508` RTX 3050 OEM | `2520`/`2560`, `2521`/`2561` RTX 3060 Laptop · `2523`/`2563` RTX 3050 Ti Laptop |
| **Ampere `GA107`/`GA107M`/`BM`** (`12`) | `SM86` / `0xC797` | `2582` RTX 3050 8GB · `2583` RTX 3050 4GB · `2584` RTX 3050 6GB | `25A0`/`25E0` RTX 3050 Ti Laptop · `25A2`/`25E2`, `25A5`/`25E5` RTX 3050 Laptop · `25AB` RTX 3050 4GB Laptop · `25AC`/`25EC` RTX 3050 6GB Laptop |
| **Ada `AD102`** (`5`) | `SM89` / `0xC997` | `2682` RTX 4090 Ti · `2684` RTX 4090 · `2685` RTX 4090 D · `2687` RTX 4080 AD102 · `2689` RTX 4070 Ti SUPER AD102 | — |
| **Ada `AD103`/`AD103M`** (`7`) | `SM89` / `0xC997` | `2702`/`2703` RTX 4080 SUPER · `2704` RTX 4080 · `2705` RTX 4070 Ti SUPER · `2709` RTX 4070 AD103 | `2717`/`2757` RTX 4090 Laptop |
| **Ada `AD104`/`AD104M`** (`6`) | `SM89` / `0xC997` | `2782` RTX 4070 Ti · `2783` RTX 4070 SUPER · `2786` RTX 4070 · `2788` RTX 4060 Ti AD104 | `27A0`/`27E0` RTX 4080 Laptop |
| **Ada `AD106`/`AD106M`** (`6`) | `SM89` / `0xC997` | `2803` RTX 4060 Ti 8GB · `2805` RTX 4060 Ti 16GB · `2808` RTX 4060 AD106 | `2820`/`2860` RTX 4070 Laptop · `2822` RTX 3050 A Laptop\* |
| **Ada `AD107`/`AD107M`** (`7`) | `SM89` / `0xC997` | `2882` RTX 4060 | `28A0`/`28E0` RTX 4060 Laptop · `28A1`/`28E1` RTX 4050 Laptop · `28A3`/`28E3` RTX 3050 A Laptop\* |

*\*RTX 3050 A Laptop (`2822`, `28A3`, `28E3`) uses **Ada Lovelace** silicon (`AD106M`/`AD107M`, `SM89`, `0xC997`, `0xC770`). Workstation `GL`/`GLM` RTX A-series / Ada Generation cards, CMP mining cards, HD Audio controllers, and engineering samples are excluded.*

Shared GPU classes across both families include `FERMI_TWOD_A` (`0x902D`), `KEPLER_INLINE_TO_MEMORY_B` (`0xA140`), `AMPERE_DMA_COPY_B` (`0xC7B5`, never Hopper `0xC8B5`), `AMPERE_CHANNEL_GPFIFO_A` (`0xC56F`), `GA102_DISP_CURSOR` (`0xC67A`), and `GA102_DISP_WINDOW_CHANNEL_DMA` (`0xC67E`).

## BIOS Requirements & Installation (Windows 98 SE)

1. **BIOS / UEFI setup:** Boot in **CSM / Legacy BIOS** mode with **Above 4G Decoding = Disabled** and **Resizable BAR = Disabled** (`NV9X.VXD` fails closed to `C:\NV9XBOOT.LOG` if `BAR0` or `BAR1` is mapped `>= 4 GB` or `BAR1 < 256 MB`).
2. **Laptop display routing:** Laptops require a hardware **MUX switch / dGPU-direct mode** (or an external display wired directly to the NVIDIA dGPU with BIOS primary VGA routing). MUXless Optimus laptops (`0x0302` 3D Controller without display output) cannot share iGPU scanout under Windows 98 SE.
3. **Stage GSP firmware locally (not bundled):** Proprietary NVIDIA firmware blobs are never committed or shipped in this repository. Extract `570.x` `GSPGA10X.BIN` locally from your own NVIDIA `570.x` driver or `linux-firmware` archive:
   ```bash
   python3 tools/extract_gsp_firmware.py --help
   ```
   Copy the resulting `GSPGA10X.BIN` to `C:\WINDOWS\SYSTEM\GSPGA10X.BIN` (or alongside `INSTALL.BAT`).
4. **Install:** Extract `nv9x-win98se-v1.0.0.1.zip`, run `INSTALL.BAT`, then in Windows 98 SE open **Device Manager → Display adapters → Update Driver → Have Disk...** and select `C:\DRIVERS\NV9X\NV9X.INF`. Reboot and review `C:\NV9XBOOT.LOG`.

## Remaining Bare-Metal Bring-Up Items

Tracked in [`docs/HARDWARE_TEST_MATRIX.md`](docs/HARDWARE_TEST_MATRIX.md):
- Replace `DIOC_VMHandle` in `src/vxd/vxd_entry.asm` with the Win98 VMM process token (`Get_Cur_Thread_Handle`) for multi-process isolation inside the System VM.
- Replace internal `nv9x_d3d_caps_t` serialization in `nv9x_d3d_get_driver_info` (`GUID_D3DExtendedCaps`) with stock `D3DHAL_D3DEXTENDEDCAPS` and add `GUID_GetDriverInfo2` (`D3DCAPS8`) for live Microsoft `D3D8.DLL`.
- Link Mesa `24.3.x` `stw_icd.c` against `src/gl/nvgl9x_winsys.c` via `scripts/build_mesa_nvc0.sh` to populate `NVGL9X.DLL`'s 336-entry `GLCLTPROCTABLE`.

## Building & Testing on Linux

```bash
# Install MinGW-w64 i686, NASM, Meson, Mako, QEMU, and Open Watcom v2
bash scripts/setup_toolchain.sh

# Clean build of host tests + all 13 Windows 98 SE / DOS binaries into dist/nv9x/
make clean && make all

# Run full offline verification suite
ctest --test-dir build --output-on-failure
python3 -m unittest discover -s tests -p "test_*.py" -v
```

## Documentation & License

- Design spec: [`docs/superpowers/specs/2026-12-26-win98se-nvidia-rtx30-40-driver-design.md`](docs/superpowers/specs/2026-12-26-win98se-nvidia-rtx30-40-driver-design.md)
- Implementation plan: [`docs/superpowers/plans/2026-12-26-nv9x-win98se-driver.md`](docs/superpowers/plans/2026-12-26-nv9x-win98se-driver.md)
- Bare-metal test matrix: [`docs/HARDWARE_TEST_MATRIX.md`](docs/HARDWARE_TEST_MATRIX.md)
- License: [MIT](LICENSE)
