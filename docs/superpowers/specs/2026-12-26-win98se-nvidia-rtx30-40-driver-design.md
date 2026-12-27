# Design Specification: Windows 98 SE Hardware-Accelerated NVIDIA RTX 3080 & RTX 40-Series Graphics Driver (`NV9X`)

**Date:** 2026-12-26
**Status:** Approved
**Target OS:** Windows 98 Second Edition (4.10.2222A), 32-bit x86 host, CSM / Legacy BIOS boot
**Target Hardware:** Desktop NVIDIA GeForce RTX 3080 (`GA102`: `10DE:2206`, `10DE:220A`, `10DE:2216`, plus sibling `GA10x` consumer SKUs) and GeForce RTX 40-series (`AD102`, `AD103`, `AD104`, `AD106`, `AD107`: RTX 4060 through RTX 4090, including SUPER SKUs)
**Upstream Reference Basis:** MIT-licensed Linux `drm/nouveau` GSP-RM (`r535`/`r570`), MIT-licensed `NVIDIA/open-gpu-kernel-modules` published hardware/class/RPC headers (`570.x` release line matched to `gsp_ga10x.bin`), Mesa `nvc0` / NAK instruction-encoding references (MIT), MIT Win9x display-driver conventions (`vmdisp9x` / `vmhal9x` / `mesa9x`), and Imagination Technologies' MIT-licensed `powervr-graphics/PowerVR-Series1` SGL release.

> **Scope note:** This document covers a multi-stage systems driver project sharing a single Ring-0 virtual-device (`nv9x.vxd`) memory, GSP-RM, and channel ABI. Design is approved; implementation proceeds strictly from the written implementation plan.

---

## 1. Intent & Why

Modern desktop GPUs such as the RTX 3080 (`GA102`) and RTX 40-series (`AD102`–`AD107`) have zero official Windows 98 SE drivers, yet share a unified GSP-RM architecture (`gsp_ga10x.bin`), NVDisplay scanout hardware, and `2D`/`CE`/`3D` command-buffer engines thoroughly documented in MIT-licensed Linux open-source drivers.

This project delivers a lean, installable Windows 98 SE graphics driver stack (`NV9X`) built directly around a surgical Ring-0 `.vxd` kernel driver (`nv9x.vxd`) that provides:
1. Native high-resolution 32bpp desktop modesetting and GPU-accelerated 2D GDI + hardware cursor.
2. Full hardware-accelerated **DOS-in-Windows-98-SE** graphics virtualization—covering VGA/EGA/CGA/Mode-X/Text, synthetic **VESA VBE 1.2/2.0/3.0** (banked + write-combined Linear Framebuffer + `4F0Ah` PM interface) scaled and CLUT-expanded on the GPU, **VBE/AF 2.0** (`C:\VBEAF.DRV`) 2D hardware acceleration, and **3dfx Glide** (authentic Dual-TMU Voodoo2 `GLIDE2X.DLL` + `GLIDE2X.OVL`, plus direct Win98 `GLIDE3X.DLL`).
3. **Direct3D 8-and-down (DirectDraw 1–7, Direct3D 3/5/6/7/8.1)** with **full GPU Hardware Transform & Lighting** (DX7 `IID_IDirect3DTnLHalDevice` and DX8.1 `D3DCREATE_HARDWARE_VERTEXPROCESSING` / `PUREDEVICE` / `MIXED_VERTEXPROCESSING`) implemented **directly inside the driver** (`nvdd32.dll`) against untouched stock Microsoft DirectX 8.1 runtime DLLs (`DDRAW.DLL`, `D3DIM.DLL`, `D3DIM700.DLL`, `D3D8.DLL`)—with zero WineD3D replacement DLLs.
4. A standalone **OpenGL 1.5/2.1 ICD** (`nvgl9x.dll`) wrapping Mesa `nvc0` over the same `nv9x.vxd` submission ABI.
5. **PowerVR Series 1 (`PCX1`/`PCX2`) Hardware Acceleration** (`SGL.DLL` + `SGLHW.INI`), implementing all 142 `PowerSGL` and `PowerSGL Direct` (`sgltri_*`) exports directly on the `AMPERE_B`/`ADA_A` 3D engine.
6. **Unified Windows 98 Control Panel Applet & Display Properties Extension (`nv9x.cpl`)**, installed automatically via `nv9x.inf` to `C:\WINDOWS\SYSTEM\NV9X.CPL` so **"NV9X Graphics"** appears automatically inside the **regular Windows 98 Control Panel** (*Start → Settings → Control Panel* / `control.exe nv9x.cpl` via `CPlApplet`) **and** injects dedicated tabs for **`NV9X` (General/Display)**, **`Direct3D`**, **`OpenGL`**, **`3dfx`**, **`PowerVR`**, and **`DOS`** into right-click Desktop → *Properties* (`desk.cpl`) → *Settings* → *Advanced...* (via `IShellPropSheetExt`, plus standalone `rundll32.exe` launch).

---

## 2. Project Sizing & Ordered Milestones

This is a **full systems-driver project**, decomposed into four ordered, independently testable milestones sharing one frozen Ring-0 ABI (`nv9x_abi.h`). Because no physical Win98 SE + RTX 3080/40xx test rig is connected yet, each milestone's primary automated exit gate executes **offline** against trace-derived `GA102`/`AD10x` PCI/MMIO/GSP-RM mocks, pushbuffer/SASS validators, and QEMU x86 DDI/VBE tests, paired with progressive fail-closed `BringupStage=1..7` diagnostics for later bare-metal runs:

1. **Milestone 1 — Core Ring-0 GSP-RM VxD & 2D GDI Desktop (`nv9x.vxd` + `nv9x.drv` + `nv9x.inf`)**
   - PCI enumeration/claim for `GA102`/`AD10x`, `< 4 GB` BAR0/BAR1 mapping, PAT Write-Combining setup, scatter-gather 4 KB `PAGEFIXED` VMM allocator, `C:\WINDOWS\SYSTEM\GSPGA10X.BIN` streaming + `FWSEC-FRTS` + WPR2 setup + RISC-V GSP-RM bootstrap + RPC message queue + best-effort watchdog-bounded warm exit (`WarmDosUnload=1`).
   - `NVDisplay` EDID probing, DP/HDMI link setup, native desktop modesetting (up to `3840x2160x32` single-buffered / `2560x1440x32` double-buffered within the 32 MB primary scanout slice), hardware cursor, and GPFIFO/DMA pushbuffer submission (`AMPERE_DMA_COPY_B` `0xC7B5`, `FERMI_TWOD_A` `0x902D`).
   - 16-bit NE display driver `nv9x.drv` with `DIBENG` fallback and GPU-accelerated 32bpp solid fills, screen-to-screen blits, and cursor updates; clean `nv9x.inf` installation seeding the unified `HKLM\Software\NV9X` registry schema (`Display`, `Direct3D`, `OpenGL`, `Glide`, `PowerVR`, `DOS`), Ring-0 `NV9X_IOCTL_RELOAD_CONFIG` + `NV9X_IOCTL_SET_GAMMA_LUT` hooks from day one, and `C:\NV9XBOOT.LOG` diagnostics.
   - *Offline exit gate:* Passes `nv9x_mock` BAR `< 4 GB` fail-closed checks, `radix3` scatter-gather + post-boot free, `r570` RPC framing, warm-exit timeout fallback, and `nv9x.drv`/GDI unit & QEMU smoke checks. *(Field target: boots to native 32bpp desktop on `GA102` and `AD10x` with zero VMM pool exhaustion.)*

2. **Milestone 2 — Minimal 3D Blit Kernel & DOS-in-Win98 Hardware Acceleration (MiniVDD + VBE + VBE/AF)**
   - Bring up a minimal `AMPERE_B` (`0xC797`) / `ADA_A` (`0xC997`) 3D channel using a tiny static, pre-assembled SM86/SM89 shader pair (baked vertex/fragment microcode, SPH header, constant buffer, and TIC/TSC descriptor slot) solely for planar Mode-X un-swizzling, 8-bit DAC-CLUT lookup, and integer/aspect GPU scaling—keeping DOS/VBE bring-up unblocked from the full D3D shader compiler.
   - `*vdd` MiniVDD integration inside `nv9x.vxd` with Ring-0 V86/DPMI `INT 10h` and VGA I/O port (`3B4h–3DFh`, `3C0h–3CFh`) virtualization—never invoking real-card VBIOS `INT 10h` once GSP-RM owns `NVDisplay`.
   - Text/CGA/EGA/VGA/Mode-X planar-to-linear GPU conversion, synthetic VESA VBE 1.2/2.0/3.0 (`4F00h–4F0Ah` including 16-bit/32-bit protected-mode bank/start/palette table), PAT write-combined LFB (`BAR1` 32–64 MB slice), banked `A0000h` 64 KB sliding window, GPU CLUT lookup, and integer/aspect-preserving GPU scaling onto `NVDisplay` (fullscreen and windowed).
   - `C:\VBEAF.DRV` (VBE/AF 2.0) backed by `FERMI_TWOD_A` / `AMPERE_DMA_COPY_B` acceleration (solid/pattern fills, screen blits, hardware cursor, linear wait/flip).
   - *Offline exit gate:* MiniVDD/VGA/Mode-X/VBE `4F00h–4F0Ah` state-machine tests, `32 MB` reported-VRAM cap, desktop restore tests, and `VBEAF.DRV` ABI/command-emission checks pass. *(Field target: clean DOS box mode switches and VBE/AF 2.0 GPU rendering.)*

3. **Milestone 3 — Native In-Driver DirectDraw 1–7 & Direct3D 3–8.1 HAL w/ Full Hardware T&L (`nvdd32.dll`)**
   - Shared-arena (above 2 GB via `makeshared`) 32-bit PE DLL (`nvdd32.dll`) registered by `nv9x.drv` through `GetDriverInfo` / `DDHALINFO` (`DDHAL_DRIVERCAPS`, `DDHAL_DDCALLBACKS`, `DDHAL_DDMISCELLANEOUSCALLBACKS`, `D3DHAL_GLOBALDRIVERDATA`, `D3DHAL_CALLBACKS`, `D3DHAL_CALLBACKS2`, `D3DHAL_CALLBACKS3`, `GUID_D3DExtendedCaps`, and `GUID_GetDriverInfo2` `D3DCAPS8`).
   - DirectDraw 1–7 hardware blits (color fill, src/dst color-key, stretch, alpha/ROP), flip chains (`Flip`, `GetFlipStatus`, `GetScanLine` / vblank wait from `NVDisplay` head counters), video-memory surface heaps spanning both `BAR1` CPU-lockable memory and High VRAM (`> 256 MB`) via `AMPERE_DMA_COPY_B` staging, and hardware overlay/gamma ramp.
   - Direct3D 3/5/6/7/8.1 hardware engine: legacy Execute Buffers (DX3) & `DrawPrimitives2` (DDI 6/7/8), full GPU **Hardware Transform & Lighting** (DX7 `IID_IDirect3DTnLHalDevice` and DX8.1 `D3DCREATE_HARDWARE_VERTEXPROCESSING` / `PUREDEVICE` / `MIXED_VERTEXPROCESSING`), hardware VRAM/BAR1 vertex & index buffers, matrix-palette skinning, texgen, user clip planes, DX7 state blocks, Z24S8 / D16 / D32 depth-stencil, DXT1–5 / mipmaps / cube maps / volume textures, and fixed-function + DX8 `vs.1.0`/`vs.1.1` / `ps.1.1–1.4` shader compiler emitting `GA102` (`AMPERE_B` `0xC797`, SM86) and `AD10x` (`ADA_A` `0xC997`, SM89) microcode and pushbuffers directly.
   - *Offline exit gate:* DDI struct-offset assertions, `GUID_D3DExtendedCaps`/`D3DCAPS8` Hardware T&L validation, hardware VB/IB ring-renaming tests, `DP2`/Execute-Buffer parser suite, and golden SM86/SM89 SASS shader encoder validation pass with zero WineD3D dependencies. *(Field target: untouched Microsoft DX8.1 runtime `dxdiag`, SDK samples, and 3DMark 2000/2001 SE.)*

4. **Milestone 4 — Dual-TMU Voodoo2 Glide (`GLIDE2X.DLL`/`.OVL`) & `GLIDE3X.DLL`, PowerVR Series 1 (`SGL.DLL`), OpenGL 1.5/2.1 ICD (`nvgl9x.dll`), Win98 Control Panel Applet & Display Properties Extension (`nv9x.cpl`), & Verification Harness**
   - Win98 `GLIDE2X.DLL` (authentic **Dual-TMU Voodoo2 `SST-2`** with exact `S12.4` sub-pixel snapping, `3 << 18` float-bias stripping, and `(0.0, 0.0)` → `(0.5, 0.5)` pixel-center alignment to avoid Voodoo3-style Glide 2.x seams), direct Win98 `GLIDE3X.DLL` (Glide 3.0), and DOS `GLIDE2X.OVL` (Watcom DPMI extenders: `DOS/4GW`, `DOS/32A`, `PMODE/W`, `CauseWay`), all built directly on top of Milestone 3's proven `AMPERE_B`/`ADA_A` 3D pushbuffer, texture, and shader backend.
   - Win98 `SGL.DLL` + `SGLHW.INI` implementing all 142 **PowerVR Series 1 (`PCX1`/`PCX2`)** `PowerSGL` and `PowerSGL Direct` (`sgltri_*`) exports (built on Imagination Technologies' MIT-licensed `PowerVR-Series1` SGL frontend over our `AMPERE_B`/`ADA_A` 3D backend, `D32FS8` inverse-W depth, stencil shadow/light volumes, and zero-copy DirectDraw presentation).
   - `nvgl9x.dll` built from **Mesa `>= 23.3`** (e.g., pinned `24.3.x` MIT release, which includes in-tree C/C++ `nvc0` support for both `0x170` Ampere since Mesa 23.0 and `0x190` Ada since Mesa 23.3—no Rust/`NAK`/Vulkan stack required in v1) backed by a thin Win98 `DeviceIoControl` winsys targeting `nv9x.vxd`'s frozen BO/VM/GPFIFO ABI.
   - Unified 6-tab Control Panel applet & COM shell extension (`nv9x.cpl`: `NV9X`, `Direct3D`, `OpenGL`, `3dfx`, `PowerVR`, `DOS`) exporting `CPlApplet` (appearing automatically in the regular Windows 98 Control Panel as **"NV9X Graphics"**) and `IShellPropSheetExt` (registered by `nv9x.inf` under Win98 `desk.cpl` `PropertySheetHandlers`), with live `NV9X_IOCTL_RELOAD_CONFIG` / `NV9X_IOCTL_SET_GAMMA_LUT` apply paths and `rundll32.exe` standalone entry.
   - Automated host-side conformance suite & synthetic PCI/GSP MMIO device model plus QEMU test scripts exercising: BAR validation, scatter-gather radix allocator, GSP RPC framing, VBE/VGA state machine transitions, DP2 stream parsing, Hardware T&L DDI/shader emission, SM86/SM89 shader emission, Voodoo2 `S12.4` pixel-center golden tests, PowerVR `SGL.DLL` 142-export/shadow-volume tests, `nv9x.cpl` `CPlApplet` + COM page-enumeration/registry-roundtrip tests, and DDI struct offsets/ABI invariants.

---

## 3. Goals, Non-Goals, and Anti-Goals

### Goals
- Support desktop **RTX 3080 (`GA102`)** and **RTX 40-series (`AD102`–`AD107`, including SUPER SKUs)** in one unified driver package using `gsp_ga10x.bin`.
- Lean Ring-0 `nv9x.vxd` footprint (`< 8 MB` steady-state host RAM after GSP firmware transfer and staging free; small Ring-0 stack frames `<= 512 bytes` per function to fit Win98's 4–8 KB Ring-0 stacks).
- Full DOS-inside-Win98-SE graphics acceleration: VGA/EGA/CGA/Mode-X/Text, VESA VBE 1.2/2.0/3.0 banked & LFB + `4F0Ah` PM table, VBE/AF 2.0 (`VBEAF.DRV`), and 3dfx Glide (`GLIDE2X.OVL`, `GLIDE2X.DLL`, `GLIDE3X.DLL`).
- Native DirectDraw 1–7 and Direct3D 3–8.1 HAL with full GPU Hardware T&L (`IDirect3DTnLHalDevice`, `PUREDEVICE`, hardware VB/IB, `vs.1.0`/`vs.1.1`) inside `nvdd32.dll` running under stock Microsoft DirectX 8.1.
- Win98 PowerVR Series 1 (`PCX1`/`PCX2`) `PowerSGL` and `PowerSGL Direct` acceleration via `SGL.DLL` + `SGLHW.INI`.
- Clean OpenGL 1.5/2.1 ICD (`nvgl9x.dll`) via Mesa `nvc0`.
- Period-authentic unified Windows 98 Control Panel applet & Display Properties extension (`nv9x.cpl`) appearing automatically both in the regular Windows 98 Control Panel (`CPlApplet`) and in right-click Desktop → *Properties* → *Settings* → *Advanced...* (`IShellPropSheetExt`) with separate tabs for `NV9X` (Adapter/Display), `Direct3D`, `OpenGL`, `3dfx`, `PowerVR`, and `DOS`.
- Reproducible Linux cross-compilation build producing a self-contained Win98 SE install package (`nv9x.inf` + binaries + checksummed firmware extraction script).

### Non-Goals (`[Builder Call]` defaults — change before approval if needed)
- **Direct3D 9 DDI / SM 2.0–3.0 in v1** `[Builder Call]`: If DirectX 9.0c is installed on Win98 SE, all DX8-and-down games continue to run natively through our DX8 DDI; a native D3D9 DDI can be added as a later milestone.
- **Pure real-mode DOS (outside Win98 SE)** `[Builder Call]`: Boots and runs against the card's stock VBIOS; `nv9x.vxd` acceleration applies to DOS VMs running inside Win98 SE.
- **Non-graphics GPU features** `[Builder Call]`: Ray tracing (RT cores), Tensor cores/DLSS, CUDA, NVENC, NVDEC, HDMI/DP audio (`10DE:228B` / AD10x HDA), SLI, and ACPI S3/S4 hibernation suspend/resume are out of scope in v1.
- **Laptop Optimus muxless internal panels & other GPU generations** `[Builder Call]`: Pre-Ampere (Turing/Pascal/Maxwell), Blackwell (`RTX 50xx`), and muxless iGPU-wired laptop internal panels are out of scope in v1 (though consumer `GA104`/`GA106` desktop IDs share `ga1xx_gpu` tables and can be enabled trivially).

### Anti-Goals (Failure even if it technically compiles/boots)
- **No WineD3D / software shim substitution** for Microsoft's `DDRAW.DLL`, `D3DIM*.DLL`, or `D3D8.DLL` for Direct3D 8-and-down.
- **No GPU VBIOS `INT 10h` execution** after GSP-RM takes ownership of `NVDisplay` (crashes or hangs GSP/MMIO state).
- **No multi-megabyte `PAGECONTIG` VMM allocations** (fragments/exhausts Win98's low physical memory and triggers BSODs).
- **No GPL-3.0 code contamination** — do not copy code from GPL-3.0 repositories (e.g., `velocity9x`); use only MIT, BSD-2/3-Clause, or dual MIT/GPL-2.0 (selecting MIT) upstream sources (`drm/nouveau`, `NVIDIA/open-gpu-kernel-modules` published headers, Mesa `nvc0`/NAK docs, `vmdisp9x`/`vmhal9x`/`mesa9x`).
- **No redistributing proprietary NVIDIA firmware blobs in the source repository** — ship a deterministic extraction/checksum tool (`tools/extract_gsp_firmware.py`) that stages `GSPGA10X.BIN` and booter images from the user's downloaded NVIDIA driver archive or Linux `linux-firmware` package.

---

## 4. Target PCI Device Coverage

All device IDs verified against `NVIDIA/open-gpu-kernel-modules` `README.md` (vendor `10DE`):

| Family | GPU Profile | Class Set | Representative Consumer Desktop PCI IDs |
|---|---|---|---|
| **Ampere `GA102`** *(primary target)* | `ga1xx_gpu` | `AMPERE_B` (`0xC797`), `GA102_DISP` (`0xC670`) | `2206` (RTX 3080 10GB), `220A` (RTX 3080 12GB), `2216` (RTX 3080 LHR), `2208` (RTX 3080 Ti), `2204` (RTX 3090), `2203` (RTX 3090 Ti), `2207` (RTX 3070 Ti GA102) |
| **Ada Lovelace `AD102`** | `ad10x_gpu` | `ADA_A` (`0xC997`), `AD102_DISP` (`0xC770`) | `2684` (RTX 4090), `2685` (RTX 4090 D), `2689` (RTX 4070 Ti SUPER AD102) |
| **Ada Lovelace `AD103`** | `ad10x_gpu` | `ADA_A` (`0xC997`), `AD102_DISP` (`0xC770`) | `2702` (RTX 4080 SUPER), `2704` (RTX 4080), `2705` (RTX 4070 Ti SUPER), `2709` (RTX 4070 AD103) |
| **Ada Lovelace `AD104`** | `ad10x_gpu` | `ADA_A` (`0xC997`), `AD102_DISP` (`0xC770`) | `2782` (RTX 4070 Ti), `2783` (RTX 4070 SUPER), `2786` (RTX 4070), `2788` (RTX 4060 Ti AD104) |
| **Ada Lovelace `AD106` / `AD107`** | `ad10x_gpu` | `ADA_A` (`0xC997`), `AD102_DISP` (`0xC770`) | `2803` (RTX 4060 Ti 8GB), `2805` (RTX 4060 Ti 16GB), `2808` (RTX 4060 AD106), `2882` (RTX 4060) |

Both `ga1xx_gpu` and `ad10x_gpu` share identical 2D, copy-engine, inline-to-memory, GPFIFO, usermode, and NVDisplay window/cursor classes:
- `FERMI_TWOD_A` (`0x902D`)
- `KEPLER_INLINE_TO_MEMORY_B` (`0xA140`)
- `AMPERE_DMA_COPY_B` (`0xC7B5`) — note: `0xC8B5` (`HOPPER_DMA_COPY_A`) is Hopper and is **not** used on `AD10x`.
- `AMPERE_USERMODE_A` (`0xC561`)
- `AMPERE_CHANNEL_GPFIFO_A` (`0xC56F`)
- `GV100_DISP_CAPS` (`0xC373`), `GA102_DISP_CURSOR` (`0xC67A`), `GA102_DISP_WINDOW_IMM_CHANNEL_DMA` (`0xC67B`), `GA102_DISP_WINDOW_CHANNEL_DMA` (`0xC67E`).

Only these classes diverge between `GA102` and `AD10x`:
- Display root / core DMA: `GA102_DISP` (`0xC670`) / `GA102_DISP_CORE_CHANNEL_DMA` (`0xC67D`) vs `AD102_DISP` (`0xC770`) / `AD102_DISP_CORE_CHANNEL_DMA` (`0xC77D`).
- 3D / Compute: `AMPERE_B` (`0xC797`) / `AMPERE_COMPUTE_B` (`0xC7C0`) vs `ADA_A` (`0xC997`) / `ADA_COMPUTE_A` (`0xC9C0`).

*(Note: GSP-RM `r535` predates the Jan 2024 RTX 40 SUPER SKUs `2689`, `2702`, `2705`, `2783`. Pinning our GSP-RM RPC table and extracted `GSPGA10X.BIN` to the **NVIDIA `570.x` (`r570`)** release line—retaining `r535` RPC compatibility layouts where identical—gives single-firmware coverage across RTX 3080 and all RTX 40/40-SUPER SKUs. `[Builder Call]`)*

---

## 5. Hardware & Windows 98 SE Constraints

### 5.1 BIOS / PCI Configuration Requirement
- Motherboard must boot in **CSM / Legacy PCI mode** with **Above 4G Decoding = Disabled** and **Resizable BAR = Disabled** so that `BAR0` (16 MB MMIO register space) and `BAR1` (256 MB VRAM aperture) sit strictly below `0xFFFFFFFF` (32-bit physical address space).
- `nv9x.vxd` reads PCI Config Space (`CM_Read_Config` / CF8h–CFCh fallback), checks bits 32–63 of 64-bit BARs, and **fails closed** with an explicit message in `C:\NV9XBOOT.LOG` (and falls back cleanly to standard VGA / safe boot) if either `BAR0` or `BAR1` lies `>= 4 GB` or if `BAR1 < 256 MB`.
- **Single GPU, single primary monitor in v1** `[Builder Call]`: If multiple `10DE` display devices are present, bind the VGA-enabled primary (`PCI Command IO/MEM` + boot display) and ignore secondary cards. Drive one active monitor in v1 (first connected DP/HDMI output or BIOS active head); multi-monitor extended desktop is deferred past v1 so the primary scanout fits cleanly inside the fixed 32 MB slice.
- **Win98 RAM ceiling note** `[Builder Call]`: Document in the install README that Win98 SE requires standard RAM limits (typically `<= 512–1024 MB` or `VCACHE`/himem patches) and is independent of VRAM size; `nv9x.vxd` never maps full 10–24 GB VRAM into CPU linear space.

### 5.2 Fixed 256 MB `BAR1` Aperture Partition Map + High VRAM Heap
Because Win98 SE runs in 32-bit protected mode with a 256 MB `BAR1` window while consumer cards carry 8–24 GB of GDDR6/GDDR6X, memory is strictly split into CPU-visible `BAR1` partitions and GPU-only High VRAM:

| Region | Physical/VRAM Range | Size | Caching (PAT) | Purpose |
|---|---|---|---|---|
| **Primary Desktop Scanout** | `BAR1 + 0x00000000` | 32 MB | WC (`PAT=1`) | Single-monitor front buffer + cursor (double-buffered up to `2560x1440x32` at ~28.1 MiB, or single-buffered `3840x2160x32` at 31.64 MiB leaving ~368 KiB for pitch alignment and 64×64 ARGB cursor). |
| **DOS VBE / VGA Window** | `BAR1 + 0x02000000` | 32 MB | WC (`PAT=1`) | Synthetic VBE 2.0/3.0 LFB pages (up to 3× `1600x1200x32` for triple-buffering), 64 KB banked alias source, planar VGA/Mode-X shadow, and Glide DOS staging. |
| **DDraw Flip / Dynamic Ring** | `BAR1 + 0x04000000` | 64 MB | WC (`PAT=1`) | DirectDraw fullscreen primary flip chains (up to 3× 1440p32 / 1080p32), dynamic vertex/index ring buffers, and constant-buffer upload ring. |
| **Lockable Surface & Ring Window** | `BAR1 + 0x08000000` | 128 MB | WC (`PAT=1`) / UC (`0x0FF00000+` for semaphores/notifiers) | CPU-lockable DDraw/D3D textures & surfaces, dynamic GPU VA bounce-mapping slots, GPFIFO pushbuffers, hardware notifier/fence pages, and OpenGL `nvc0` mappable BOs. |
| **High VRAM (GPU-Only Heap)** | `VRAM 256 MB .. (Total - WPR2)` | ~7.5–23.5 GB | GPU-only (DMA) | Render targets, `Z24S8`/`D16`/`D32` depth-stencil buffers, tiled/block-linear mipmaps, DXT1–5/cube/volume textures, shader code heap, Mesa `nvc0` device-local BOs. Accessed by CPU only via `AMPERE_DMA_COPY_B` (`0xC7B5`) bounce transfers through `BAR1`. |
| **WPR2 / GSP-RM Carveout** | Top of VRAM | ~128–160 MB | GSP-locked | Signed `gsp_ga10x.bin` image, RISC-V booter stack, heap, and GSP-RM internal metadata (exact size derived from `FWSEC-FRTS` & `r570` memory-layout calculation). |

### 5.3 Win98 SE VMM Memory Budget & Scatter-Gather Firmware Loading
- `C:\WINDOWS\SYSTEM\GSPGA10X.BIN` (~40–55 MB depending on `r570` revision) **must never** be allocated with `PAGECONTIG`.
- At `Init_Complete`, `nv9x.vxd` uses Ring-0 file I/O (`R0_OpenCreateFile` / `R0_ReadFile` via `IFSMgr`) to stream `GSPGA10X.BIN` (and small `FWSEC`/booter blobs if extracted separately) directly into a scatter-gather list of **4 KB `PAGEFIXED` pages** addressed through a **2-level radix page table** (matching Nouveau's `r535_gsp_libos_init` `radix3` descriptor).
- Once the GSP Falcon/RISC-V bootloader completes `DMA` from host radix3 pages into VRAM WPR2 and emits `GSP_INIT_DONE`, `nv9x.vxd` **immediately frees all firmware staging pages** back to VMM.
- Steady-state Ring-0 host RAM target: **`< 8 MB`** (RPC queues, `cmdq`/`msgq` rings, radix tables, GPFIFO/pushbuffer control blocks, VGA shadow buffer, shader cache metadata, and tracking tables).
- **Ring-0 stack discipline:** Keep every VxD function stack frame `<= 512 bytes` (no large stack arrays; allocate scratch structs from a pre-reserved VxD pool or static per-device lock-guarded buffer).

### 5.4 PAT Write-Combining (`IA32_CR_PAT`)
- Many CSM/modern motherboards exhaust fixed/variable MTRRs before `BAR1` or mark the PCIe aperture Uncached (`UC`).
- On `Device_Init`, `nv9x.vxd` checks `CPUID.01h:EDX[16]` (PAT support), reads MSR `0x277` (`IA32_CR_PAT`), installs `WC` (`0x01`) in an unused PAT slot (typically `PAT4`, preserving Win98/BIOS entries `0–3`), and applies `PWT/PCD/PAT` bits on the PTEs covering `BAR1` WC partitions (`_ModifyPageBits` / direct PTE update with TLB flush & `WBINVD`), while leaving `BAR0` MMIO and semaphore/doorbell pages strictly `UC`. If PAT is unavailable on an older CPU, fall back to variable MTRR setup if a free pair exists, else log a WC-disabled performance warning.

### 5.5 Win98 SE Shared-Arena PE DLL Constraint & Synchronization
- Win98 SE's 16-bit GDI/DDraw thunk layer cannot pass 64 KB+ flat VRAM pointers safely to per-process DLLs. `nvdd32.dll` (and `nvgl9x.dll` winsys state if shared) is linked with `--image-base 0xB0000000` (above 2 GB shared arena) and post-processed with a build tool (`tools/makeshared.c`) setting `IMAGE_SCN_MEM_SHARED` on shared code/data sections and recomputing the PE checksum—following the proven `vmhal9x` MIT pattern.
- **Process-local resource rule:** Open VxD `HANDLE`s / Win32 file handles are never stored in shared globals across processes. Each calling process opens `\\.\NV9X.VXD` on attach (stored in TLS/per-process table keyed by PID), while GPU VA objects, VRAM handles, and flip/channel state live inside `nv9x.vxd` with per-PID cleanup on `DESTROY_PROCESS` / `THREAD_TERM`.
- **Single-queue serialization `[Builder Call]`:** Rather than risking multi-engine lock inversions inside Win98 VMM, `nv9x.vxd` owns dedicated GPU channels (Display Core/Window/Cursor, Kernel CE/2D channel, and per-context 3D GPFIFO channels) protected by a non-sleeping spin/mutex layer (deferred outside paging-lock / ISR contexts). `VMM` paging calls are strictly forbidden inside ISR or DPC/timer callbacks.

---

## 6. Approaches Considered & Rationale

| Approach | Summary | Trade-offs | Decision |
|---|---|---|---|
| **1. Surgical Nouveau-GSP (`r535`/`r570`) Ring-0 VxD + Native HAL/Mesa `nvc0`** | Port only the compact MIT-licensed `drm/nouveau` GSP bootstrap (`FWSEC`, WPR2, RISC-V boot, `cmdq`/`msgq` RPC, NVDisplay, GPFIFO) cross-referenced against `open-gpu-kernel-modules` `570.x` headers (~15–25K LOC in `nv9x.vxd`). Pair with `nv9x.drv`, `*vdd` MiniVDD/VBE/VBEAF/Glide, native `nvdd32.dll` D3D3–8.1 HAL, and Mesa `nvc0` OpenGL ICD. | Minimal Ring-0 RAM and stack usage; clean 32-bit x86 codebase covering RTX 3080 and all RTX 40/40-SUPER SKUs; exact pushbuffer/channel ABI needed by native D3D HAL, Glide, and Mesa `nvc0`. Requires explicitly wiring only the GSP RPCs we actually need (init, display, FB/VAS, channel, CE/GR alloc, telemetry). | **Selected by user** |
| **2. Full `NVIDIA/open-gpu-kernel-modules` (`OpenRM` + `NVKMS`) in VxD** | Link NVIDIA's full ~935K–1.1M LOC `src/nvidia` + `src/nvidia-modeset` through a Win98 VMM `os-interface.h` shim; translate Mesa/D3D submissions into `NvRmAlloc`/`NvRmControl`. | Gets verbatim DP/HDMI link-training and board quirk tables, *but* NVIDIA dropped 32-bit x86 support after branch `535.x` (breaking clean builds for newer RTX 40 SUPER IDs), massive Ring-0 heap risks Win98 VMM exhaustion alongside GSP firmware, and exposes an alien kernel ABI to D3D/Mesa. | Rejected |
| **3. Full Linux `drm/nouveau` + `TTM` via `LinuxKPI` Shim in VxD** | Port Linux DRM core, `TTM`, `gpuvm`, `dma_fence`, and `nouveau` wholesale behind a Linux compatibility shim, exposing `DRM_IOCTL_NOUVEAU_*`. | Near-zero user-space changes for Mesa `nvc0`, *but* Linux `TTM`/`dma_fence` assume POSIX virtual-memory fault migration and preemptive kernel threads incompatible with Win98 VMM non-reentrant paging locks and 4–8 KB Ring-0 stacks. | Rejected |

---

## 7. Detailed Subsystem Architecture

```text
  16-bit GDI       DOS VM (V86/DPMI)       Win32 DDraw/D3D3-8.1       Win32 Legacy/GL      control/desk.cpl
      │        INT 10h/3xxh/VBEAF/OVL      (stock DX8.1 + HW T&L)   [sgl.dll] [nvgl9x.dll]    [nv9x.cpl]
 [nv9x.drv]   [VBEAF.DRV / GLIDE2X.OVL]         [nvdd32.dll]        (PowerVR) (Mesa nvc0)   (CPL + 6 tabs)
 (16-bit NE)     (16/32 PM + *vdd trap)     (Shared-arena PE >2GB)      │          │             │
      │                    │                Native DP2 + SM86/89        │          │      HKLM\Software\NV9X
      └────── PM API ──────┴────────────── DeviceIoControl (NV9X_IOCTL_*) ───────────────────────┘
                                         ▼
                ┌───────────────────────────────────────────────────────┐
                │            nv9x.vxd  (32-bit Ring-0 LE)               │
                │  • PCI BAR0/BAR1 <4GB + PAT WC + IFSMgr R0 FW load    │
                │  • 4KB PAGEFIXED scatter-gather + radix3 GSP boot     │
                │  • GSP-RM r570 RPC (NVDisplay, VMM, FIFO, CE, 2D, 3D) │
                │  • High-VRAM buddy heap + BAR1 bounce/DMA manager     │
                │  • MiniVDD VGA/VBE/Mode-X trap + GPU CLUT/scaler      │
                └──────────────────────────┬────────────────────────────┘
                                           ▼
                   GSPGA10X.BIN (WPR2) ──► GA102 (RTX 3080) / AD10x (RTX 40xx)
```

### 7.1 Packaging & Build Artifacts
All binaries are cross-compiled on Linux (zero manual Windows compilation required):

| Artifact | Format | Toolchain | Install Destination | Role |
|---|---|---|---|---|
| `nv9x.vxd` | 32-bit LE VxD | Open Watcom v2 (`wcc386`/`wlink`) + `nasm` (dynamic `DEV_DYNAMIC_DEVICE` + static `display` MiniVDD) | `C:\WINDOWS\SYSTEM\NV9X.VXD` | Ring-0 GSP-RM driver, VRAM/BAR1 manager, MiniVDD, IOCTL/PM server |
| `nv9x.drv` | 16-bit NE DLL | Open Watcom v2 (`wcc`/`wlink` + `wasm`/`nasm`, `__loadds` callbacks) | `C:\WINDOWS\SYSTEM\NV9X.DRV` | 16-bit GDI display driver, `DIBENG` fallback, `DDHALINFO` registration |
| `nvdd32.dll` | 32-bit PE DLL (`0xB0000000`) | `i686-w64-mingw32-gcc` + `tools/makeshared` | `C:\WINDOWS\SYSTEM\NVDD32.DLL` | Native DirectDraw 1–7 + Direct3D 3/5/6/7/8.1 HAL w/ HW T&L & SM86/SM89 compiler |
| `nvgl9x.dll` | 32-bit PE DLL | `i686-w64-mingw32-gcc` (+ Mesa `nvc0` build) | `C:\WINDOWS\SYSTEM\NVGL9X.DLL` | OpenGL 1.5/2.1 ICD over `nv9x.vxd` IOCTLs |
| `sgl.dll` | 32-bit PE DLL | `i686-w64-mingw32-gcc` | `C:\WINDOWS\SYSTEM\SGL.DLL` | PowerVR `PCX1`/`PCX2` `PowerSGL` & `PowerSGL Direct` 3D driver (142 exports) |
| `sglhw.ini` | INI config | Generated by build/INF | `C:\WINDOWS\SGLHW.INI` | Default `32x32` tile/region & PCX2 compatibility settings |
| `vbeaf.drv` | VBE/AF 2.0 flat blob | Open Watcom v2 / `nasm` | `C:\VBEAF.DRV` | DOS VBE/AF 2.0 accelerated 2D driver |
| `glide2x.ovl` | 32-bit DOS/DPMI driver | Open Watcom v2 + `nasm` | `C:\WINDOWS\SYSTEM\GLIDE2X.OVL` | DOS 3dfx Glide 2.x hardware driver |
| `glide2x.dll` / `glide3x.dll` | 32-bit PE DLL | `i686-w64-mingw32-gcc` | `C:\WINDOWS\SYSTEM\` | Win32 3dfx Glide 2.x (Voodoo2) / 3.x hardware driver |
| `nv9x.cpl` | 32-bit PE CPL + COM DLL | `i686-w64-mingw32-gcc` + `windres` | `C:\WINDOWS\SYSTEM\NV9X.CPL` | Regular Win98 Control Panel applet (`CPlApplet`) + Display Properties shell extension (`NV9X`, `Direct3D`, `OpenGL`, `3dfx`, `PowerVR`, `DOS` tabs) + `rundll32` launcher |
| `GSPGA10X.BIN` *(+ booter images if split)* | Firmware blobs | Extracted locally via `tools/extract_gsp_firmware.py` | `C:\WINDOWS\SYSTEM\GSPGA10X.BIN` | Pinned `570.x` GSP-RM firmware (not committed to git) |
| `nv9x.inf` + `install.bat` | INF / DOS stager | Generated by build | Package root | Device Manager "Have Disk" install + `C:\DRIVERS\NV9X` staging |

> **VxD Device ID (`[Builder Call]`):** Allocate a configurable private VxD ID (default `0x7D90`, distinct from `open_nvx_windows`'s `0x7D00`, overridable in `nv9x_abi.h` and `nv9x.inf`) for the 16:32 PM entry point, plus standard `Win32_DeviceIoControl` dispatch via `\\.\NV9X.VXD` so 32-bit user-mode DLLs never depend on the PM ID.

### 7.2 Ring-0 `nv9x.vxd` Architecture
1. **PCI & Hardware Init (`Sys_Critical_Init` / `Device_Init` / `Init_Complete`):**
   - Claim matching `10DE` display adapter via `ConfigMg` (`CM_Get_Alloc_Log_Conf`). Verify `BAR0` (16 MB) and `BAR1` (256 MB) `< 4 GB`; map with `_MapPhysToLinear`.
   - Identify exact chip (`NV_PMC_BOOT_0` / `PMC_BOOT_42`), selecting `ga1xx_gpu` or `ad10x_gpu` descriptor table (class IDs, FB partitions, TPC/SM mask, SEC2/GSP boot registers).
   - Enable PCI Bus Mastering (`Command |= 0x06`), initialize PAT WC on `BAR1` WC partitions, and hook hardware IRQ via `VPICD` (prefer legacy PCI INTx line routed by BIOS since Win98 SE lacks native MSI-X kernel plumbing; verify `NV_PMC_INTR` / GSP interrupt acknowledge and keep bounded poll fallback if IRQ sharing stalls `[Builder Call]`).
   - At `Init_Complete` (after `IFSMgr` is online), stream `GSPGA10X.BIN` into `PAGEFIXED` 4 KB pages via `R0_ReadFile`, parse ELF sections (`libos`, `fwimage`, signature blob), locate & run `FWSEC-FRTS` from the card's VBIOS expansion ROM (`BAR0 + 0x300000` PCI Data Structure/Falcon image) to carve out WPR2 at top of VRAM, boot `GSP` RISC-V via `SEC2` scrub/bootstrapper (following `drm/nouveau` `ga102`/`ad102` + `r535`/`r570` sequence), verify `GSP_INIT_DONE`, and immediately free host staging pages.
2. **GSP-RM `r570` RPC Layer:**
   - Bidirectional lock-free ring queues (`cmdq` CPU→GSP, `msgq` GSP→CPU) in coherent `PAGEFIXED` system RAM, plus chunked RPC continuation for messages `> 4 KB`.
   - Minimum required RPC surface (derived from `drm/nouveau` `r535`/`r570` + `open-gpu-kernel-modules` published structs):
     - `GSP_SET_SYSTEM_INFO`, `GSP_GET_STATIC_INFO` (VRAM size, SM/GPC/TPC counts, active heads/SORs/connectors, clock domains)
     - `RM_ALLOC` / `RM_FREE` / `RM_CONTROL` for root client, device, subdevice, `NVDisplay` (`0xC670`/`0xC770`), GPU Virtual Address Space (`VMM`), `USERMODE` (`0xC561`), `GPFIFO` (`0xC56F`), `CE` (`0xC7B5`), `GR`/`2D`/`I2M`/`3D` (`0x902D`/`0xA140`/`0xC797`/`0xC997`).
     - Async event handling (`GSP_EVENT`: hotplug, vblank, RC error/Xid logging to `C:\NV9XBOOT.LOG`, GSP halt guard).
     - `NVDisplay` DPCD/AUX/I2C EDID read, link-rate training (DP 1.4 / HDMI 2.0/2.1 TMDS/FRL fallback handled by GSP-RM), head modeset, cursor surface update, and flip/vblank readback.
     - Note: Check `r535` vs `r570` struct versioning explicitly in `gsp_rpc.c` (matching the pinned `570.x` `gsp_ga10x.bin` header ABI).
3. **VRAM & GPU Virtual Address Manager:**
   - **BAR1 buddy/slab allocator** segmented into the 4 fixed partitions (§5.2).
   - **High-VRAM buddy allocator** covering `[256 MB .. WPR2_LO - 1]`, aligned to 64 KB (big-page / block-linear friendly) with 4 KB small-page sub-slab for tiny descriptors/shaders.
   - **40-bit GPU virtual address (VA) space** (`nvkm_vmm`-style 4-level/5-level page tables written via `CE` or mapped window & flushed via GSP/TLB invalidation RPC): every BO carries a GPU VA handle; `BAR1`-backed BOs additionally hold a CPU linear pointer mapped into the caller's process (or shared arena for `nvdd32.dll`).
   - **Async DMA Copy Engine (`0xC7B5`)** helper exposed both internally (scanout updates, DOS planar/VBE staging, High-VRAM uploads/readbacks) and to user-space via fences/semaphores.
4. **Frozen Ring-0 ABI (`nv9x_abi.h`):**
   - `NV9X_IOCTL_GET_CAPS` (PCI ID, chip family, 3D class `0xC797`/`0xC997`, VRAM total/free, BAR1 partition info, ABI version)
   - `NV9X_IOCTL_MODE_LIST` / `MODE_SET` / `MODE_GET` / `GET_SCANLINE` / `WAIT_VBLANK` / `CURSOR_SET`
   - `NV9X_IOCTL_BO_ALLOC` / `BO_FREE` / `BO_MAP` / `BO_UNMAP` / `BO_DMA_COPY` (supports `BAR1_SCANOUT`, `BAR1_FLIP`, `BAR1_RING`, `BAR1_LOCKABLE`, `VRAM_ONLY`, `SYS_COHERENT_GART`)
   - `NV9X_IOCTL_CHAN_CREATE` / `CHAN_DESTROY` / `CHAN_SUBMIT` (GPFIFO pushbuffer batch + fence value) / `CHAN_WAIT_FENCE` / `CHAN_QUERY_FENCE`
   - `NV9X_IOCTL_BLIT_2D` (kernel helper for 16-bit `nv9x.drv` and `VBEAF.DRV`)
   - `NV9X_IOCTL_SET_GAMMA_LUT` (256×16-bit RGB hardware `NVDisplay` LUT) and `NV9X_IOCTL_RELOAD_CONFIG` (live Ring-0 config reload + shared generation counter bump for user-mode DLLs)
   - `NV9X_IOCTL_DOS_STATE` / `GLIDE_DISPATCH` (private gate for MiniVDD & `GLIDE2X.OVL`)
   - Per-PID handle table in `nv9x.vxd` ensures every BO/channel allocated by a crashing game is automatically fenced, drained, and freed on process exit.
5. **Diagnostic & Failure Policy:**
   - Every boot stage (`PCI`, `BAR`, `PAT`, `FW_LOAD`, `FWSEC`, `GSP_BOOT`, `DISPLAY`, `DDI`) writes timestamped lines to a bounded ring/file (`C:\NV9XBOOT.LOG`, capped at 256 KB, plus optional COM1 `0x3F8` serial mirror controlled by registry `SerialLog=1` `[Builder Call]`).
   - Registry key `BringupStage=1..7` lets future bare-metal testers halt safely after any individual stage (`1=PCI/BAR`, `2=PAT`, `3=FW_LOAD`, `4=FWSEC`, `5=GSP_BOOT`, `6=DISPLAY`, `7=FULL`) and inspect logs without risking a blind hang.
   - Any GSP timeout/RC error increments a fault counter, drains/stops only the offending channel, never loops infinitely inside Ring-0, and logs the Xid code.
6. **Best-Effort Warm Exit / "Restart in MS-DOS Mode" (`WarmDosUnload=1` `[Builder Call]`):**
   - On `System_Exit` (including Windows 98 SE "Restart in MS-DOS mode" and clean shutdown), when `WarmDosUnload=1` (default enabled), `nv9x.vxd` sends `GSP_RM_FINI`, invokes the `570.x` `booter_unload` Falcon image to tear down GSP-RM and unlock `WPR2` (followed by PCIe `FLR` if supported by the board capability header), and restores legacy VGA text mode `03h` via standard register programming.
   - Guarded by a strict **1500 ms watchdog timeout**: if a board VBIOS refuses warm `WPR2` handback or times out, `nv9x.vxd` logs the status and proceeds immediately with non-blocking exit so shutdown and M1 bring-up are never wedged.

### 7.3 16-bit Display Driver (`nv9x.drv`)
- Built as a 16-bit NE DLL using Open Watcom v2 (`__loadds` on all GDI/DIB callbacks) following the MIT `vmdisp9x` / `DIBENG` architecture.
- **Desktop 2D acceleration:** Handles `BitBlt` (32bpp solid fills `PATCOPY`, `SRCCOPY` screen-to-screen blits, and simple ROPs) via `PM API -> nv9x.vxd` `FERMI_TWOD_A` (`0x902D`) / `AMPERE_DMA_COPY_B` (`0xC7B5`) command emission directly into `BAR1` primary scanout (keeping software `DIBENG` shadow coherent on readback/complex ROPs `[Builder Call]`: run `DibEngine=1` only for unaccelerated primitives or `DibEngine=0` shadow-sync path—whichever avoids bypassing `BitBlt`, explicitly verified in M1 tests).
- **Hardware cursor:** Uses `GA102_DISP_CURSOR` (`0xC67A`) 64×64 ARGB cursor surface in `BAR1` for tear-free zero-CPU cursor motion.
- **Mode enumeration & switching:** Populates GDI mode list strictly from GSP-RM decoded monitor EDID timings plus standard VESA aspect modes (`640x480` through `3840x2160` at 8/16/32bpp). `[Builder Call]` Desktop and DirectDraw exclusive fullscreen switches reprogram physical `NVDisplay` timings for native 16bpp/32bpp modes (preserving exact CRT/panel refresh pacing for `GetScanLine`/`WAIT_VBLANK`); `P8` 8bpp and packed 24bpp modes (which `NVDisplay` does not scan out natively) run via GPU CLUT/conversion onto a 32bpp scanout surface, and an optional registry flag `ScaleAllModes=1` keeps `NVDisplay` at native panel timing for all modes.
- **DDraw/D3D registration:** Implements `Control(QUERYESCSUPPORT / DCICOMMAND)` and `GetDriverInfo` / `DDHALINFO` thunking directly to `nvdd32.dll` (`DD_HAL_VERSION`, `HAL_Init`).

### 7.4 DOS-in-Win98-SE Hardware Acceleration (Milestone 2, Glide in Milestone 4)
When a user launches any DOS game in a **fullscreen or windowed DOS VM** inside Windows 98 SE:

1. **MiniVDD & `INT 10h` / VGA I/O Virtualization (`nv9x.vxd`):**
   - Registers as the Win98 Display MiniVDD with `*vdd` (`VDD_Register_Mini_VDD`) and installs V86/DPMI `INT 10h` hooks plus I/O traps on legacy VGA ports (`3B4h/3B5h`, `3C0h–3CFh`, `3D4h/3D5h`, `3DAh` retrace status).
   - **Never calls the physical GPU's VBIOS `INT 10h` post-boot.** All register reads/writes update a virtual VGA state block (`CRTC`, `Sequencer`, `GC`, `AC`, `256x18-bit DAC`).
   - **Supported legacy DOS standards:**
     - **Text modes (`00h–03h`, `07h`, 80×25/80×50):** Rasterized via built-in ROM/soft font atlas onto the GPU display window (hardware cursor blinking & attribute colors).
     - **CGA (`04h–06h`), EGA (`0Dh–10h`), VGA (`12h`, `13h` `320x200x256`), and Mode-X / Tweaked unchained VGA (`320x240`, `320x400`, `360x480`):** Planar 4-plane writes trapped/mirrored from `A0000h–AFFFFh` (dirty-page tracked via VMM `_Assign_Device_V86_Pages` + `_Hook_V86_Page` write-fault/poll tick), uploaded to `BAR1` DOS slice, converted + DAC-CLUT expanded on GPU via **static pre-assembled SM86/SM89 planar/CLUT shaders** on a minimal `AMPERE_B` (`0xC797`) / `ADA_A` (`0xC997`) channel (unblocked from M3's full compiler), and page-flipped on `CRTC` Start Address (`0Ch`/`0Dh`) changes.
     - **Simulated vertical retrace (`3DAh` bit 3):** Locked to real `NVDisplay` head vblank counter (60 Hz / panel refresh or 70 Hz virtualized Mode 13h pacing `[Builder Call]`: pace `3DAh` vsync at `NVDisplay` native vblank to eliminate tearing, with optional `70Hz` timer override via registry).
2. **Synthetic VESA VBE 1.2 / 2.0 / 3.0 Engine:**
   - Exposes complete `INT 10h AX=4F00h–4F0Bh` inside the DOS VM:
     - `4F00h`: Returns `VBE2` signature, OEM string `"NV9X Virtual VBE 3.0"`, capabilities (8-bit DAC switchable, non-VGA controller clear for compatibility, stereoscopic/triple-buffer flags), and total advertised VRAM capped to `32 MB` (`BAR1` DOS slice; prevents signed-16-bit/32-bit overflow bugs in classic DOS games like Build Engine / Quake!).
     - `4F01h`: Curated mode table (`640x400`, `640x480`, `800x600`, `1024x768`, `1280x960`, `1280x1024`, `1600x1200` at 8/15/16/24/32bpp; plus `320x200`/`320x240`/`320x400`/`512x384` low-res VBE modes for DOS4GW games). Linear Framebuffer `PhysBasePtr` points directly to the `BAR1 + 0x02000000` PAT Write-Combined slice.
     - `4F02h`: Sets virtual mode (`D14` LFB bit, `D15` preserve memory bit) with zero physical monitor re-sync delay—the GPU keeps `NVDisplay` running at native panel resolution and updates the scaler viewport instantly!
     - `4F05h`: Fast banked window control remapping `A0000h–AFFFFh` 64 KB window over the `BAR1` DOS slice via VMM page-table remap (no slow CPU bounce copy for LFB-less VBE 1.2 games).
     - `4F06h`/`4F07h`: Logical scanline length & hardware Display Start (supports **triple buffering** and **hardware scrolling**; `4F07h BL=02h/80h` schedules flip on `NVDisplay` vblank).
     - `4F08h`/`4F09h`: 6-bit/8-bit DAC & hardware palette load uploaded to GPU CLUT.
     - `4F0Ah`: Exposes a genuine **16-bit/32-bit Protected-Mode Interface table** (bank switch, display start, palette set) callable directly from DPMI games without V86 mode-switch overhead!
     - `4F0Bh`: Refresh-rate / pixel-clock query & stub (reports `NVDisplay` native refresh).
   - **GPU Scaling (`NVDisplay` window scaler or baked M2 `AMPERE_B`/`ADA_A` shader blit):** Fullscreen mode scales `4:3` / `320x200` (optional `4:3` aspect-correction, integer scaling, or nearest/bilinear filter configurable via registry `DosScaling=aspect|integer|stretch` `[Builder Call]`) with zero black-screen monitor mode flicker. Windowed DOS box blits the converted surface directly into the GDI window rect via `nv9x.drv`.
   - **Clean Exit / Alt-Tab:** On `WM_SETFOCUS` loss, Alt-Tab, or DOS VM exit, `nv9x.vxd` restores the Win98 desktop scanout pointer and cursor in one atomic display flip while keeping the background VM's virtual framebuffer alive in `BAR1` (or evicted to High VRAM if multiple DOS VMs run concurrently).
3. **VBE/AF 2.0 (`C:\VBEAF.DRV`):**
   - Implements VESA Accelerator Functions 2.0 relocatable header & 32-bit flat entry points (`SetMode`, `SetBank`, `SetDisplayStart`, `WaitTillIdle`, `DrawScan`, `DrawRect`, `DrawLine`, `BitBlt`, `BitBltSys`, `SrcTransBlt`, `SetCursor`, `MoveCursor`, `SetPaletteData`, `EnableDirectAccess`).
   - Backed via ring/IOCTL calls into `nv9x.vxd`'s `FERMI_TWOD_A` (`0x902D`) and `AMPERE_DMA_COPY_B` (`0xC7B5`) engine—accelerating Allegro, Build Engine ports, and SciTech-enabled DOS titles directly on the GPU.
4. **3dfx Glide (`GLIDE2X.DLL`, `GLIDE3X.DLL`, `GLIDE2X.OVL` — Milestone 4):**
   - Built atop Milestone 3's proven `AMPERE_B`/`ADA_A` 3D pushbuffer, TIC/TSC descriptor, and shader pipeline (no duplicate 3D bring-up).
   - **Primary Target — Authentic Dual-TMU Voodoo2 (`SST-2`):** Exposes 2 TMUs (`GR_TMU0` + `GR_TMU1`), reporting 4 MB framebuffer + 2×4 MB TMU memory for Win98 `GLIDE2X.DLL` (highest priority) and DOS `GLIDE2X.OVL`, plus direct Win98 `GLIDE3X.DLL` (Glide 3.0 `grVertexLayout` / `grDrawVertexArray` / clip & window coords).
   - **Voodoo2 Alignment & Sub-Pixel Accuracy (preventing Voodoo3 Glide 2.x seams):**
     - Detects and strips the classic Glide 2.x `3 << 18` (`12582912.0f`) float snap-bias trick used by Win98 titles.
     - Snaps screen-space `x`/`y` coordinates to exact Voodoo2 `S12.4` (`1/16` pixel) fixed-point.
     - Applies the exact `+0.5` pixel-center offset converting Voodoo2 integer `(0.0, 0.0)` pixel centers to `AMPERE_B`/`ADA_A` `(0.5, 0.5)` half-integer raster centers—preventing the UI/tile misalignment and seam artifacts that afflicted Voodoo3 cards under Glide 2.x games. (`GLIDE3X.DLL` uses native float guard-band coordinates without `3 << 18` bias assumptions.)
   - **Full Voodoo2 Feature Set:** Single-pass Dual-TMU `grTexCombine` (`TMU1 -> TMU0 -> Color/Alpha Combine`) compiled via the SM86/SM89 shader backend, trilinear/`lodblend`, `P8`/`NCC` YIQ palette tables, 64-entry fog table LUT, chroma-key, GPU-side texture decoding (`RGB565`, `ARGB1555`, `ARGB4444`, `P8`/`NCC`/`AP88`, mipmaps), and `BAR1`-staged linear `grLfbLock` read/write (`RGB565`/`ARGB1555`/`Z16`).
   - **IPC & Extender Scope (`[Builder Call]`):** Win98 `GLIDE2X.DLL` and `GLIDE3X.DLL` share the same Glide-to-NV9X command-encoder C core over `\\.\NV9X.VXD` IOCTLs (no Glide-to-D3D/OpenGL double-translation layer) and are validated first. DOS `GLIDE2X.OVL` communicates via the protected-mode DPMI/VxD private gate targeting the standard Watcom 32-bit DPMI `.OVL` ABI (`DOS/4GW`, `DOS/32A`, `PMODE/W`, `CauseWay`).

### 7.5 Native DirectDraw 1–7 & Direct3D 3–8.1 HAL (`nvdd32.dll`, Milestone 3)
Built directly inside the driver against **untouched stock Microsoft DirectX 8.1** (`DDRAW.DLL`, `D3DIM.DLL`, `D3DIM700.DLL`, `D3D8.DLL`):

1. **DirectDraw 1–7 HAL (`DDHAL_*`):**
   - Surface allocation router:
     - Primary & back buffers (`DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP`) → `BAR1` Flip Partition (`0x04000000`), aligned to `NVDisplay` pitch rules.
     - Frequently locked dynamic/2D offscreen surfaces → `BAR1` Lockable Partition (`0x08000000`).
     - Large static textures, Z-buffers, and render targets → High VRAM (`> 256 MB`), lazily staged through a reusable `BAR1` bounce ring via `AMPERE_DMA_COPY_B` (`0xC7B5`) on `Lock`/`Unlock` (never exposing fake software RAM heaps that break hardware apps).
   - Hardware `Blt`: `DDBLT_COLORFILL`, `SRCCOPY`, `SRCCOLORKEY`, `DSTCOLORKEY`, stretching, mirror flags, and `DDBLTFX_ROP` via `FERMI_TWOD_A` (`0x902D`) / `AMPERE_DMA_COPY_B` (`0xC7B5`).
   - Hardware `Flip`, `GetFlipStatus`, `WaitForVerticalBlank`, `GetScanLine` (read straight from `NVDisplay` head RG scanout counter), `SetColorKey`, `SetPalette`, `SetGammaRamp` (hardware LUT), and `UpdateOverlay` (window-plane composition via `GA102_DISP_WINDOW_CHANNEL_DMA` `0xC67E`).
   - **DirectDraw VRAM size reporting (`[Builder Call]`):** Report capped virtual `dwVidMemTotal`/`dwVidMemFree` (e.g., `256 MB` or `512 MB` max in `DDCAPS` legacy 32-bit fields while keeping the real High VRAM allocator behind it) so DX3–DX7 games with signed 32-bit math never see negative VRAM (`-1024 MB`) and refuse to start!

2. **Direct3D 3 / 5 / 6 / 7 / 8.1 HAL (`D3DHAL_*` & `DrawPrimitives2`):**
   - Exposes all three DDI tables:
     - **DDI 2/3/5 (`D3DHAL_CALLBACKS` + `Execute`):** Legacy DX3 execute buffers translated internally into the same canonical `nv9x_dp2_cmd` draw path.
     - **DDI 6/7 (`D3DHAL_CALLBACKS2`, `D3DHAL_CALLBACKS3`, `DrawPrimitives2`):** Full DX6/7 token stream (`D3DDP2OP_VIEWPORTINFO`, `WINFO`, `RENDERSTATE`, `TEXTURESTAGESTATE`, `SETRENDERTARGET`, `CLEAR`, `POINTS`/`LINELIST`/`LINESTRIP`/`TRIANGLELIST`/`TRIANGLESTRIP`/`TRIANGLEFAN`, indexed variants, `CREATEVERTEXSHADER`/`SETVERTEXSHADER`/`SETSTREAMSOURCE`/`SETINDICES`, `CREATEPIXELSHADER`/`SETPIXELSHADER`, `SETTRANSFORM`, `MULTIPLYTRANSFORM`, `CREATELIGHT`, `SETLIGHT`, `SETMATERIAL`, `SETCLIPPLANE`, `STATESET`, `CLIPSTATUS`, `SETPALETTE`, `UPDATEPALETTE`).
     - **DDI 8.1:** Advertises `D3DPTEXTURECAPS_MIPMAP | CUBEMAP | VOLUMEMAP | DXT`, `D3DFORMAT` (`X8R8G8B8`, `A8R8G8B8`, `R5G6B5`, `X1R5G5B5`, `A1R5G5B5`, `A4R4G4B4`, `P8`, `DXT1–5`, `D16`, `D24S8`, `D24X8`, `D32`), `VS 1.0/1.1`, `PS 1.1–1.4`, max 8 texture stages, stencil ops, W-buffering, fog (vertex & table/range), specular, and hardware point sprites.
   - **Explicit Hardware Transform & Lighting Contract (`IDirect3DTnLHalDevice` & DX8.1 Hardware/Pure/Mixed Vertex Processing):**
     - **Mandatory DDI Flags:** Advertises `D3DDEVCAPS_HWTRANSFORMANDLIGHT | D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_HWVERTEXBUFFER | D3DDEVCAPS_HWINDEXBUFFER | D3DDEVCAPS_PUREDEVICE` across `D3DHAL_GLOBALDRIVERDATA`, `GUID_D3DExtendedCaps` (`D3DHAL_D3DEXTENDEDCAPS`), and `GUID_GetDriverInfo2` (`D3DCAPS8`).
     - **Exact T&L Capabilities:**
       - `dwMaxActiveLights = 8` (directional, point, spot with range, attenuation, cone angles, and local-viewer specular).
       - `wMaxUserClipPlanes = 6` (mapped directly to `AMPERE_B`/`ADA_A` hardware clip distances).
       - `wMaxVertexBlendMatrices = 4`, `dwMaxVertexBlendMatrixIndex = 255` (multi-weight `D3DFVF_XYZB1..B5` + `D3DFVF_LASTBETA_UBYTE4` indexed matrix-palette skinning).
       - `dwMaxStreams = 16`, `dwVertexShaderVersion = D3DVS_VERSION(1, 1)`, `dwMaxVertexShaderConst = 96` (`c0..c95` + `a0.x` relative addressing).
       - `dwVertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_TEXGEN_SPHEREMAP | D3DVTXPCAPS_MATERIALSOURCE7 | D3DVTXPCAPS_DIRECTIONALLIGHTS | D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER | D3DVTXPCAPS_TWEENING`.
       - Wide hardware guard-band limits (`-1e8f .. +1e8f`) to prevent unwanted CPU clipping fallback.
     - **Driver-Managed Hardware Vertex & Index Buffers:** Implements `DDSCAPS_VIDEOMEMORY | DDSCAPS2_VERTEXBUFFER` and DX8 index buffers inside `CanCreateSurface` / `CreateSurface` / `Lock` / `Unlock`. Dynamic buffers use lock-free `DISCARD` / `NOOVERWRITE` ring renaming inside the 64 MB `BAR1` PAT Write-Combined ring (`0x04000000`); static buffers reside in High VRAM and upload via `AMPERE_DMA_COPY_B` (`0xC7B5`).
     - **Unified Pre-Transformed & Untransformed Streams:** Seamlessly handles pre-transformed `D3DFVF_XYZRHW` vertices (HUDs/UI) alongside untransformed `D3DFVF_XYZ` streams for DX8 `MIXED_VERTEXPROCESSING` and DX7 apps.
   - **Native Pushbuffer & SM86 / SM89 Shader Backend:**
     - **Zero-dependency embedded IR → SASS emitter** (built inside `nvdd32.dll`, referencing MIT Mesa `nvc0` / NAK instruction encoding docs):
       1. *Frontend:* Parses either (a) D3D fixed-function state key (FVF/transform/lighting/texgen/fog/up to 8 `TSS` combiner stages/alphatest) or (b) DX8 `vs.1.0`/`vs.1.1` / `ps.1.1–1.4` bytecode tokens into a compact SSA-free virtual register IR (`mov`, `add`, `mul`, `mad`, `dp3`, `dp4`, `rcp`, `rsq`, `max`, `min`, `cmp`, `tex`, `texcoord`, `texkill`, `texbem`, plus relative `a0.x` indexing).
       2. *Optimizer (minimal & deterministic):* Dead-code elimination, constant folding, algebraic peephole, bounded register allocation (targeting fixed scratch `<= 32` GPRs — trivial on Ampere/Ada's 255-GPR file).
       3. *Encoder:* Emits native 128-bit instruction words for **SM86 (`GA102`, `AMPERE_B` `0xC797`)** and **SM89 (`AD10x`, `ADA_A` `0xC997`)**—note SM86 and SM89 share the same Volta/Ampere/Ada 128-bit encoding with minor family opcode/header flags selected by `chip_arch`.
       4. *Cache:* Keyed hash cache in process/VRAM shader heap (evict-oldest at 8 MB VRAM cap) so steady-state frame draws incur zero recompilation.
     - **T&L & Primitive Submission:** Uploads dynamic vertices into the `BAR1` WC upload ring (`0x04000000`), maps constant buffers (`c0–c95` VS, `c0–c7` PS, matrices/lights/fog) to a GPU constant-buffer ring, binds TIC/TSC texture & sampler descriptor pools in High VRAM, and emits `AMPERE_B`/`ADA_A` inline-method pushbuffers submitted to `nv9x.vxd` via `NV9X_IOCTL_CHAN_SUBMIT`.
     - **Fence Coherency:** Every render target, back buffer, and texture carries a `last_fence` value. `Lock` / `Flip` / CPU `Blt` waits only on that resource's fence (never draining the whole GPU unnecessarily), eliminating pipeline stalls while preventing corruption.
     - **Hardware T&L fallback safety:** Full `vs.1.0`/`vs.1.1` and fixed-function T&L (8 lights, 4-bone indexed vertex blending, 6 user clip planes) execute on the GPU; unsupported exotic tokens (if any) fail cleanly in `ValidateTextureStageState` / `CreateVertexShader` with the proper `D3DERR_*` code so the stock Microsoft DX8 runtime falls back gracefully rather than hanging.

### 7.6 OpenGL 1.5/2.1 ICD (`nvgl9x.dll`, Milestone 4)
- Compiled from MIT-licensed **Mesa `>= 23.3` `nvc0`** (e.g., pinned `24.3.x` release line via `i686-w64-mingw32-gcc`) with a custom thin `nv9x` winsys replacing `libdrm_nouveau`:
  - Upstream Mesa `nvc0` supports both `0x170` Ampere (`AMPERE_B` `0xC797`, added in Mesa 23.0) and `0x190` Ada (`ADA_A` `0xC997`, added in Mesa 23.3) in C/C++—avoiding any Rust/`NAK`/Vulkan stack dependency inside `nvgl9x.dll` in v1 (Mesa `nvc0`'s ceiling is Ada, which matches our target GPU list; `Zink`+`NVK`+`NAK` is only needed post-v1 if Blackwell is ever added).
  - `[Builder Call]` Keep `nvdd32.dll`'s D3D8-and-down IR→SM86/SM89 emitter as a self-contained zero-dependency C module (referencing MIT `nv50_ir`/NAK encoding docs) rather than embedding Mesa/Vulkan inside the shared-arena PE DLL.
  - Allocates BOs via `NV9X_IOCTL_BO_ALLOC` / `BO_MAP`, tracks GPU VAs, and submits `nvc0` pushbuffers straight through `NV9X_IOCTL_CHAN_SUBMIT` (sharing the exact same `AMPERE_B` `0xC797` / `ADA_A` `0xC997` hardware queues!).
  - Implements WGL ICD callbacks (`DrvCreateContext`, `DrvMakeCurrent`, `DrvSetPixelFormat`, `DrvSwapBuffers`, `DrvCopyContext`, `DrvGetProcAddress`, `DrvShareLists`) using the same `NVDisplay`/`AMPERE_DMA_COPY_B` present path as DirectDraw.
  - Note: OpenGL 3+/4.x core-profile features supported by Mesa `nvc0` remain disabled or gated behind a registry flag until GL 1.5/2.1 Win98 games (Quake 1–3, Half-Life, Unreal, Doom 3-class legacy GL) are verified.

### 7.7 PowerVR Series 1 `SGL.DLL` (`PowerSGL` & `PowerSGL Direct`, Milestone 4)
- Built from Imagination Technologies' MIT-licensed `powervr-graphics/PowerVR-Series1` SGL frontend paired with a native `NV9X` GPU backend over `\\.\NV9X.VXD` (`AMPERE_B` `0xC797` / `ADA_A` `0xC997`)—replacing the missing `VSGL.VXD` and CPU tile rasterizer:
  - **Exact ABI Compatibility:** Exports all **142 functions at exact alphabetical ordinals** matching Matrox m3D `4.1.1.5` `SGL.DLL`. Supports:
    - `PowerSGL Direct` (`sgltri_triangles`, `sgltri_quads`, `sgltri_sprites`, `sgltri_shadow`, `sgltri_lightvol`, `sgl_create_texture`, `sgl_set_texture_extended`, `sgl_use_ddraw_mode`, `sgl_use_address_mode`).
    - High-level `PowerSGL` retained scene-graph lists, infinite planes, convex meshes, and lights.
    - PowerVR MiniGLs (`opengl32.dll` / `pvrgl.dll` for GLQuake and Quake II).
  - **Zero-Copy Presentation:** `sgl_use_ddraw_mode` binds `nvdd32.dll` `BAR1`/High-VRAM surfaces directly for GPU-direct rendering without CPU round-trips; `sgl_use_address_mode` uses `AMPERE_DMA_COPY_B` (`0xC7B5`) readback into the caller's memory buffer.
  - **Authentic PCX2 Rendering Semantics on SM86/SM89:**
    - Uses a **32-bit float inverse-W (`D32FS8`)** depth buffer matching PCX2's `0..1` `fInvW` precision with no Z-fighting.
    - Uses hardware **two-sided 8-bit stencil** for `sgltri_shadow` and `sgltri_lightvol` shadow/light volume passes.
    - Executes ordered opaque → punch-through → sorted translucent passes on the GPU (eliminating CPU region-list sorting bottlenecks on `PowerSGL Direct` paths).
    - Emulates authentic PCX2 single-hue **intensity-Gouraud shading** by default (matching real m3D/Apocalypse 3Dx output), with an optional `FullRGBGouraud=0|1` registry toggle `[Builder Call]`.
  - **Game Compatibility Files:** Installer writes `C:\WINDOWS\SGLHW.INI` (`[Default] SW_XRegionSize=32`, `SW_YRegionSize=32`) and `HKLM\SOFTWARE\PowerVR` defaults, and `SGL.DLL` serves those defaults in-process so games that read `sglhw.ini` directly (such as *POD 2.0*) never divide by zero.

### 7.8 Windows 98 Control Panel Applet & Display Properties Extension (`nv9x.cpl`, Milestone 4)
Installed automatically by `nv9x.inf` to `C:\WINDOWS\SYSTEM\NV9X.CPL` so it serves **both** as a standalone icon (**"NV9X Graphics"**) in the regular Windows 98 Control Panel (*Start → Settings → Control Panel*) **and** as period-authentic tabs inside right-click Desktop → *Properties* (`desk.cpl`) → *Settings* → *Advanced...*—sharing one pure C binary with zero MFC/ATL runtime dependencies:

1. **Dual Entry-Point Architecture (`CPlApplet` + COM `IShellPropSheetExt`) inside `%11%\nv9x.cpl`:**
   - Pure C Win32/COM in-proc 32-bit PE binary built with `i686-w64-mingw32-gcc` + `windres` (embedded icon + compiled Win32 dialog templates) and `COMCTL32.DLL` `CreatePropertySheetPageA` / `PropertySheetA`.
   - **Standard Windows 98 Control Panel Applet (`CPlApplet`):** Because `nv9x.inf` installs `NV9X.CPL` into `C:\WINDOWS\SYSTEM\`, Windows 98 `CONTROL.EXE` / Explorer `Controls Folder` discovers it automatically with zero extra registry stubs. Handles `CPL_INIT`, `CPL_GETCOUNT` (returns `1`), `CPL_INQUIRE` / `CPL_NEWINQUIRE` (embedded NV9X GPU icon resource, name `"NV9X Graphics"`, info tip `"Configure NVIDIA RTX 3080 / RTX 40-Series Display, Direct3D, OpenGL, 3dfx, PowerVR, and DOS settings"`), `CPL_DBLCLK` (opens a standalone modal `PropertySheetA` hosting all 6 tabs), `CPL_STARTWPARMS` (supports direct tab selection such as `control.exe nv9x.cpl,,3` or `control.exe nv9x.cpl,,3dfx`), `CPL_STOP`, and `CPL_EXIT`.
   - **Display Properties Shell Extension (`IShellPropSheetExt`):** `LoadLibraryA` loads `.cpl` PE binaries identically to `.dll` binaries. Exports `DllGetClassObject`, `DllCanUnloadNow`, `DllRegisterServer`, and `DllUnregisterServer` (`IClassFactory`, `IShellExtInit`, `IShellPropSheetExt::AddPages`, and `ReplacePage` stub). `nv9x.inf` registers `HKCR\CLSID\{7D90C001-4E56-3958-9853-454746583031}\InProcServer32` (`ThreadingModel = "Apartment"`, `%11%\nv9x.cpl`) under **both**:
     1. The adapter's software key: `HKR,"shellex\PropertySheetHandlers\NV9XPanels",,,"{7D90C001-4E56-3958-9853-454746583031}"`, and
     2. The system Display Advanced key: `HKLM,"Software\Microsoft\Windows\CurrentVersion\Controls Folder\Display\shellex\PropertySheetHandlers\NV9XPanels",,,"{7D90C001-4E56-3958-9853-454746583031}"` (also mirrored safely under `Device` / `Display` lookups where applicable on Win98 SE `desk.cpl`).
   - Both entry points reuse the **exact same 6 dialog templates and page procedures** with zero code duplication.
   - **Deduplication & active-driver guard:** Uses a per-property-sheet handle flag (so dual `HKR` + `Controls Folder\Display` enumeration never adds duplicate tabs) and probes `\\.\NV9X.VXD` on `AddPages`: stays completely hidden inside `desk.cpl` if the user switches back to Standard VGA, and shows an explicit *Offline / Safe Mode* status banner if opened via Control Panel while `nv9x.vxd` is unloaded.
   - **Standalone launcher & optional tray helper:** Exports `Nv9xOpenControlPanel` (`rundll32.exe nv9x.cpl,Nv9xOpenControlPanel`) for direct opening and automated testing, plus an optional lightweight system-tray quick-menu (`EnableTrayIcon=0|1`, default `0` `[Builder Call]`) for fast resolution/VSync/gamma switching.

2. **Property Sheet Layout (Win98 *Control Panel → NV9X Graphics* & *Display Properties → Settings → Advanced*):**
```text
┌──────────────────────────────────────────────────────────────────────┐
│ NVIDIA GeForce RTX 3080 / RTX 40xx (NV9X) Properties            [?][x]│
├──────────────────────────────────────────────────────────────────────┤
│ [General][Adapter][Monitor][Performance]  (in desk.cpl Advanced)     │
│ [ NV9X ][ Direct3D ][ OpenGL ][ 3dfx ][ PowerVR ][ DOS ]             │
├──────────────────────────────────────────────────────────────────────┤
│   (Tab-specific hardware info, sliders, combos & checkboxes)         │
│                                              [ Restore Defaults ]    │
├──────────────────────────────────────────────────────────────────────┤
│                                        [ OK ]  [ Cancel ]  [ Apply ] │
└──────────────────────────────────────────────────────────────────────┘
```

3. **Dedicated Tabs & Unified `HKLM\Software\NV9X\<Section>` Schema:**
   - **`NV9X` Tab (`HKLM\Software\NV9X\Display` — Adapter Telemetry, Scaling, Color & Diagnostics):**
     - *Live read-only telemetry (`NV9X_IOCTL_GET_CAPS`):* Exact GPU marketing name & chip (`GA102` / `AD102`–`AD107`), PCI ID, physical VRAM vs `BAR1` 256 MB aperture & PAT Write-Combining state, GSP-RM `r570` firmware status, and active DP/HDMI connector + EDID native mode.
     - *Controls:* Desktop/Fullscreen Scaling (`ScaleAllModes`: physical mode switch vs GPU panel-native scaling + `4:3` aspect/integer/stretch), live Hardware Color LUT sliders (**Brightness**, **Contrast**, **Gamma** `0.50–2.50` + *Reset 1.0* via `NV9X_IOCTL_SET_GAMMA_LUT`), `WarmDosUnload` ("Restart in MS-DOS mode" GSP unload), `SerialLog` (`COM1` `0x3F8` mirror), `EnableTrayIcon`, and **View `C:\NV9XBOOT.LOG`** button.
   - **`Direct3D` Tab (`HKLM\Software\NV9X\Direct3D` — `nvdd32.dll` Direct3D 3–8.1 & DirectDraw):**
     - *Controls:* VSync (`VSyncMode`: `App Controlled` / `Always On` / `Always Off`), Max Pre-Rendered Frames (`MaxPendingFrames`: `1`–`3`, default `2`), **Hardware Transform & Lighting** (`EnableHwTnL`: `Enabled` default vs `Force Software T&L` compatibility debug), **Reported VRAM Cap** (`ReportedVramMB`: `64` / `128` / `256` default / `512` MB for signed-32-bit DX3–DX7 games), Anisotropic Filtering override (`Anisotropy`: `App` / `2x` / `4x` / `8x` / `16x`), Mipmap Filtering (`Trilinear`: `Bilinear` / `Trilinear`), Mipmap LOD Bias slider (`LodBiasQuarterSteps`: `-3.0` to `+3.0`), DXT1–5 Texture Compression toggle, W-Buffer toggle, and Alternate Texel-Center (`-0.5` early DX5/DX6 UI alignment fix) toggle.
   - **`OpenGL` Tab (`HKLM\Software\NV9X\OpenGL` — `nvgl9x.dll` Mesa `nvc0` ICD):**
     - *Controls:* VSync / Swap Interval (`VSyncMode`: `App` / `On` / `Off`), Anisotropic Filtering override (`App` / `2x`–`16x`), Texture Bit Depth (`App` / `Force 16-bit` / `Force 32-bit`), Default Depth/Stencil Precision (`Match Desktop` / `16-bit Z16` / `32-bit Z24S8`), S3TC/DXTn compression toggle, **Classic Extension String Limiter** (`LimitExtensions4KB=1` default — prevents *Quake II* / *Half-Life* / *SiN* / *Kingpin* `GL_EXTENSIONS` buffer-overflow crashes), and **Max Reported GL Version** (`2.1 Compatibility` default / `1.5 Legacy` / `Full Mesa nvc0`).
   - **`3dfx` Tab (`HKLM\Software\NV9X\Glide` — `GLIDE2X.DLL`, `GLIDE3X.DLL`, `GLIDE2X.OVL`):**
     - *Controls:* Hardware Identity (`BoardType`: `Voodoo2 Dual-TMU (12 MB)` default vs `Voodoo1 Single-TMU (6 MB)`), **Voodoo2 `S12.4` Sub-Pixel Snap & `+0.5` Pixel-Center Alignment** (`Voodoo2PixelCenterFix=1` default — prevents Voodoo3 Glide 2.x HUD/tile seams), `3 << 18` Snap-Bias Stripper (`StripSnapBias=1` default), Internal Resolution Override (`App Native` / `2x Integer` / `1024x768` / `1280x960` / `Desktop 4:3`), `grBufferSwap` VSync (`App` / `On` / `Off`), **3dfx CRT Gamma Boost** slider (`1.00–2.00`, default `1.30`), Texture Filtering (`Bilinear` / `Trilinear` / `Point`), 16-bit `RGB565` Dither Simulation toggle, and `grLfbLock` Mode (`Fast Write BAR1` vs `Full Synchronous Readback`).
   - **`PowerVR` Tab (`HKLM\Software\NV9X\PowerVR` + `C:\WINDOWS\SGLHW.INI` — `SGL.DLL`):**
     - *Controls:* **Gouraud Shading Mode** (`FullRGBGouraud`: `Authentic PCX2 Single-Hue Intensity` default vs `Full RGB Gouraud`), Hardware Profile (`PCX2 (4 MB)` default vs `PCX1`), `SGLHW.INI` Tile/Region Size (`32x32` default / `64x32`, kept synchronized in `C:\WINDOWS\SGLHW.INI` on *Apply*), Translucent Pass Sorting (`Order-Accurate GPU Passes` vs `Fast Alpha`), Two-Sided Stencil Shadow & Light Volumes (`EnableShadowVolumes=1` default), Texture Filtering (`App` / `Force Bilinear` / `Anisotropic 4x–16x` / `Nearest`), Internal Resolution Scale (`1x Native` / `2x` / `Desktop 4:3`), Fog & 16-bit Dithering toggles, and `ScrollLock` BMP Frame Capture hotkey toggle.
   - **`DOS` Tab (`HKLM\Software\NV9X\DOS` — MiniVDD, VESA VBE 1.2–3.0 & `VBEAF.DRV`):**
     - *Controls:* Fullscreen Scaling (`DosScaling`: `4:3 Aspect Pillarboxed` default / `Integer Crisp` / `Stretch Fullscreen`), Scaling Filter (`DosFilter`: `Sharp Nearest` default / `Bilinear`), VGA `3DAh` Retrace Pacing (`VgaRetraceMode`: `Native Monitor VSync` default vs `70 Hz Classic Mode 13h Timer`), **Reported VBE VRAM Cap** (`VbeVramMB`: `8` / `16` / `32` MB default), VBE 2.0/3.0 LFB toggle (`EnableVbeLfb=1` default; off forces banked VBE 1.2 compatibility), `C:\VBEAF.DRV` 2D Hardware Acceleration toggle, and Text-Mode Font (`9x16 Crisp` vs `8x16`).

4. **Live Apply & Per-Tab Defaults:**
   - Clicking **Apply** / **OK** writes `HKLM\Software\NV9X\*` (and `C:\WINDOWS\SGLHW.INI` for PowerVR region size) and issues `NV9X_IOCTL_RELOAD_CONFIG` to bump a shared config generation counter in `nv9x.vxd`.
   - `NVDisplay` gamma LUT (`NV9X_IOCTL_SET_GAMMA_LUT`), scaling mode, and DOS MiniVDD settings take effect immediately without rebooting; user-mode DLLs (`nvdd32.dll`, `nvgl9x.dll`, `glide*.dll`, `sgl.dll`) pick up changes immediately on `Flip`/`SwapBuffers` (for VSync/gamma) or next context/device creation. Every tab includes a **Restore Defaults** button.

---

## 8. Verification & Test Strategy

Because no physical RTX 3080/40xx GPU or Windows 98 SE license is currently connected, **all four milestones are designed, built, and verified offline end-to-end** against two tiers of tooling:

1. **Automated Host-Side Unit & Emulation Suite (`tests/`):**
   - ABI size/offset static assertions verifying Win98 `DDHALINFO`, `D3DHAL_GLOBALDRIVERDATA`, `VBEInfoBlock`, `ModeInfoBlock`, `VBEAF` header, `GSP` `r570` RPC structs, and `NV9X_IOCTL_*` payloads.
   - Trace-derived synthetic PCI/BAR/MMIO/GSP-RM mock (`nv9x_mock`) running the `nv9x.vxd` core C logic on Linux to verify: `< 4 GB` BAR fail-closed guard, `radix3` scatter-gather builder + post-boot free, High-VRAM/BAR1 buddy allocator fragmentation & leak checks, `r570` RPC chunking/error recovery, and `WarmDosUnload=1` 1500 ms watchdog fallback.
   - MiniVDD VGA/Mode-X/VBE state-machine tests (register writes, bank switching, `4F00h–4F0Ah` contracts, `32 MB` reported-VRAM cap, desktop restore).
   - Direct3D `DP2`/Execute-Buffer parser + fixed-function/`vs.1.0`/`vs.1.1`/`ps.1.1–1.4` → SM86/SM89 SASS encoder golden-test vectors (validated structurally against Mesa NAK encoding tables) plus `nvc0` pushbuffer packet checksums.
   - **Hardware T&L DDI & shader tests:** Verify `GUID_D3DExtendedCaps` / `D3DCAPS8` T&L flags, hardware VB/IB `DISCARD`/`NOOVERWRITE` ring renaming, 8-light + 4-bone indexed matrix-palette skinning + `SPHEREMAP` + 6 clip-plane SM86/SM89 vertex-shader emission, and `vs.1.1` `a0.x` relative addressing.
   - **Voodoo2 Glide 2.x / 3.0 golden tests:** Verify `3 << 18` float-bias stripping, exact `S12.4` fixed-point vertex snapping, `+0.5` pixel-center conversion to `AMPERE_B`/`ADA_A` raster coordinates, Dual-TMU `grTexCombine` shader emission, and linear `grLfbLock` staging symmetry.
   - **PowerVR `SGL.DLL` tests:** Verify all 142 exports at exact alphabetical Matrox m3D `4.1.1.5` ordinals, `sglhw.ini` default fallback (`SW_XRegionSize=32`, `SW_YRegionSize=32`), and `sgltri_*` opaque/punch-through/translucent + two-sided stencil shadow/light-volume GPU pushbuffer emission.
   - **Control Panel (`nv9x.cpl`) `CPlApplet` + COM & config tests:** Verify `CPlApplet` (`CPL_INIT`, `CPL_GETCOUNT == 1`, `CPL_INQUIRE`/`CPL_NEWINQUIRE` `"NV9X Graphics"` icon/strings, `CPL_STARTWPARMS` numeric and named tab jumps, `CPL_STOP`/`CPL_EXIT`) and `DllGetClassObject` → `IClassFactory` → `IShellExtInit` / `IShellPropSheetExt::AddPages` registering all 6 property pages (`NV9X`, `Direct3D`, `OpenGL`, `3dfx`, `PowerVR`, `DOS`), deduplicating dual `HKR` + `Controls Folder\Display` invocations, round-tripping every `HKLM\Software\NV9X\*` setting + `SGLHW.INI` sync + *Restore Defaults*, and dispatching `NV9X_IOCTL_RELOAD_CONFIG` / `NV9X_IOCTL_SET_GAMMA_LUT`.
2. **QEMU / Guest Integration & Progressive Field Diagnostics:**
   - Milestone 1–2 boot smoke tests in QEMU (`qemu-system-i386` with mock/VGA + Win98 SE image when supplied) verifying `nv9x.vxd` load, `nv9x.drv` GDI, `INT 10h`/VBE path.
   - `BringupStage=1..7` fail-closed registry gate and explicit bare-metal / VFIO test checklist (`docs/HARDWARE_TEST_MATRIX.md`) for physical RTX 3080 (`GA102`) and RTX 40-series (`AD10x`) cards covering BIOS settings, `C:\NV9XBOOT.LOG` capture, Win98 *Control Panel → NV9X Graphics* (`nv9x.cpl`) and `desk.cpl` → *Settings → Advanced* 6-tab checks, `dxdiag`, 3DMark 2000/2001 SE (Hardware T&L tests), DOS VBE/VBEAF/Glide titles, Win98 Voodoo2 Glide 2.x UI/tile alignment titles, Win98 Glide 3.0 titles, PowerVR SGL titles (*Unreal*, *POD 2.0*, *MDK*, PowerVR MiniGL), and Quake 2/3 OpenGL.

---

## 9. Licensing & Third-Party Hygiene
- Repository license: **MIT** (compatible with all upstream code references).
- Allowed upstream references/code:
  - Linux `drivers/gpu/drm/nouveau/` (MIT)
  - `NVIDIA/open-gpu-kernel-modules` published headers & RPC structs (MIT dual-licensed; select MIT)
  - Mesa `nvc0` / NAK encoding docs & OpenGL driver (MIT)
  - `JHRobotics/vmdisp9x`, `vmhal9x`, `mesa9x` patterns (MIT)
  - Imagination Technologies `powervr-graphics/PowerVR-Series1` SGL release (MIT)
  - FreeBSD `linuxkpi` helpers if any (BSD-2-Clause)
- Disallowed: GPL-3.0 code (including `velocity9x`), GPL-2.0-only kernel code, and committing NVIDIA proprietary firmware binaries.

---

## 10. Builder Calls Summary (Defaults Chosen — Confirm or Override)
1. **`[Builder Call]` D3D9 deferred beyond v1:** Stock DX8.1 / DX9.0c runtimes run DX8-and-down natively via our DX8 DDI; DX9 DDI / SM 2.0–3.0 is left for a post-v1 milestone.
2. **`[Builder Call]` Pure real-mode DOS excluded:** DOS-in-Win98-SE uses our MiniVDD/VBE/VBEAF/Glide driver; raw DOS outside Windows uses the card's VBIOS.
3. **`[Builder Call]` Non-graphics engines & S3/S4 excluded in v1:** RT/Tensor/DLSS/CUDA/NVENC/NVDEC, HDMI/DP audio, SLI, ACPI suspend/resume, and muxless Optimus laptop panels are out of scope for v1.
4. **`[Builder Call]` GSP-RM firmware pinned to `570.x` (`r570`):** Ensures unified `gsp_ga10x.bin` coverage for both RTX 3080 (`GA102`) and Jan 2024 RTX 40 SUPER SKUs (`2689`, `2702`, `2705`, `2783`) that postdate `535.113.01`.
5. **`[Builder Call]` Private VxD Device ID `0x7D90`:** Avoids colliding with `open_nvx_windows`'s `0x7D00` during evaluation; configurable in `nv9x_abi.h` / `nv9x.inf`.
6. **`[Builder Call]` Single primary GPU, single primary monitor in v1 + capped DX VRAM reporting:** Binds the primary VGA-enabled `10DE` device and drives one active DP/HDMI monitor (double-buffered up to `2560x1440x32` or single-buffered `3840x2160x32` inside the 32 MB scanout slice; multi-monitor extended desktop deferred past v1). Caps legacy `DDCAPS` reported VRAM (256–512 MB) while backing allocations with full High VRAM to avoid signed 32-bit overflow in 1996–2002 games.
7. **`[Builder Call]` Legacy PCI INTx via `VPICD` + bounded poll fallback:** Win98 SE lacks native MSI-X plumbing; default to BIOS-assigned INTx with clean poll fallback if IRQ sharing stalls.
8. **`[Builder Call]` Native `NVDisplay` timing switch for desktop/DDraw + `DosScaling=aspect|integer|stretch`:** Desktop/DDraw 16/32bpp modes switch physical `NVDisplay` timings (with GPU conversion for `P8`/`24bpp` and optional `ScaleAllModes=1`); DOS VBE keeps native timing with `aspect` scaling by default and `3DAh` paced to native vblank (optional `70Hz` override); `SerialLog=1` mirrors `C:\NV9XBOOT.LOG` to COM1.
9. **`[Builder Call]` Milestone ordering & standalone shader backend:** M2 uses a minimal static pre-assembled SM86/SM89 shader pair for Mode-X/CLUT/scaling (unblocking DOS/VBE from M3's full compiler); Glide & PowerVR move to M4 atop M3's proven 3D backend; `nvdd32.dll` keeps a zero-dependency C IR→SM86/SM89 emitter; `nvgl9x.dll` pins Mesa `>= 23.3` `nvc0` (`0x170` Ampere + `0x190` Ada in C/C++, no Rust/`NAK`/Vulkan in v1).
10. **`[Builder Call]` Best-effort watchdog-bounded `WarmDosUnload=1` on `System_Exit`:** Attempts `GSP_RM_FINI` + `booter_unload` WPR2 unlock (and PCIe `FLR` if advertised) + VGA text mode `03h` restore with a strict 1500 ms watchdog timeout, falling back to non-blocking exit if a board VBIOS refuses warm handback.
11. **`[Builder Call]` Watcom DPMI `.OVL` extender target & Win98-first Glide validation:** `GLIDE2X.OVL` targets the standard Watcom 32-bit DPMI ABI (`DOS/4GW`, `DOS/32A`, `PMODE/W`, `CauseWay`), while Win98 `GLIDE2X.DLL` (Dual-TMU Voodoo2) and `GLIDE3X.DLL` (Glide 3.0) are validated first.
12. **`[Builder Call]` PowerVR v1 scope & intensity-Gouraud default:** PowerVR v1 targets Win98 `SGL.DLL` (`PowerSGL` + `PowerSGL Direct`, 142 exports) + `SGLHW.INI` with authentic PCX2 single-hue intensity-Gouraud shading by default (`FullRGBGouraud=0|1` override). Early DOS-only PowerVR executables that statically link SGL and poke raw NEC/VideoLogic `PCX1`/`PCX2` (`1033:002A` / `1033:0046`) PCI registers directly are deferred past v1.
13. **`[Builder Call]` Unified Control Panel applet & Display Properties integration (`nv9x.cpl`):** Single `%11%\nv9x.cpl` PE binary exporting `CPlApplet` (regular Windows 98 Control Panel icon `"NV9X Graphics"`) and `IShellPropSheetExt` (`HKR\shellex\PropertySheetHandlers` + `Controls Folder\Display\shellex\PropertySheetHandlers` for *Settings → Advanced...*) with 6 tabs (`NV9X`, `Direct3D`, `OpenGL`, `3dfx`, `PowerVR`, `DOS`) plus `rundll32` standalone entry and optional disabled-by-default tray quick-menu (`EnableTrayIcon=0`); per-application game profile auto-detection is deferred past v1 in favor of live-applied global subsystem tabs.

---

## 11. What Is Left to the Builder
- Exact internal field layout and versioning magic of private `NV9X_IOCTL_*` payloads inside `nv9x_abi.h`.
- Internal hash-table sizing and eviction policy for the 8 MB SM86/SM89 compiled-shader cache and TIC/TSC descriptor pools.
- Internal buddy-allocator block-size buckets and fragmentation-coalescing logic for `BAR1` partitions and High VRAM.
- Exact `DIBENG` bypass/shadow-sync threshold heuristic for `nv9x.drv` 2D acceleration (as long as M1 correctness & icon-rendering tests pass).
- Exact makefile/CMake build orchestration and `tools/extract_gsp_firmware.py` archive parser implementation details.
- Selecting the exact representative set of synthetic unit-test fixtures and golden SM86/SM89 shader test vectors.
