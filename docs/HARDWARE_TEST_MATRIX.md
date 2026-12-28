# NV9X Windows 98 SE Hardware Test Matrix

This checklist guides bare-metal and VFIO validation of the `NV9X` Windows 98 SE
driver package (`dist/nv9x/`, 13 staged artifacts) on physical NVIDIA Ampere
(`GA102`–`GA107`, desktop & laptop) and Ada Lovelace (`AD102`–`AD107`, desktop & laptop) GPUs.

> **Proprietary Firmware Notice:** No NVIDIA `*.BIN` firmware files are bundled
> in this repository or in `dist/nv9x/`. Extract `GSPGA10X.BIN` locally before
> hardware boot (see Section 2).

---

## 1. Host Platform & BIOS Prerequisites

| Setting | Required Value | Rationale |
|---|---|---|
| Boot Mode | **CSM / Legacy BIOS** | Windows 98 SE requires real-mode BIOS / INT 10h bring-up |
| Above 4G Decoding | **Disabled** | Keeps `BAR0` (16 MB) and `BAR1` (256 MB) strictly `< 4 GB` for 32-bit Ring-0 addressing |
| Resizable BAR (ReBAR) | **Disabled** | Preserves fixed 256 MB `BAR1` aperture layout (`nv9x_abi.h`) |
| Primary Display Adapter | PEG / PCIe slot (or MUXed laptop dGPU) with RTX 30/40-series | Single primary VGA GPU, single active DP/HDMI/panel output (v1) |
| Chipset RAM Visible to Win98 | `<= 512 MB` (or `MaxPhysPage` patched) | Avoids Win98 SE `VCACHE` / high-RAM boot hangs unrelated to `NV9X` |
| Serial Debug Console (optional) | `COM1` (`0x3F8`, 115200 8N1) | Mirrors `C:\NV9XBOOT.LOG` when `SerialLog=1` |

> **Laptop / Mobile Prerequisites:** A hardware **MUX switch / dGPU-direct display mode**
> (or an external HDMI/DisplayPort output wired directly to the NVIDIA dGPU with BIOS
> primary VGA routing) is required on Windows 98 SE. MUXless Optimus laptops that expose
> the dGPU as a `0x0302` 3D Controller without dedicated display output cannot share
> iGPU scanout under Windows 98 SE. Legacy CSM, `Above 4G Decoding = Disabled`, and
> `ReBAR = Disabled` (or equivalent `< 4 GB` BAR mapping under VFIO/BIOS) still apply.

### Supported PCI IDs (`inf/nv9x.inf` — 85 IDs: 49 desktop + 36 laptop)

- **Ampere `GA102` Desktop (8, `0xC797` 3D, `0xC670` Disp, `0xC7B5` CE, `SM 8.6`):** `2203`, `2204`, `2205`, `2206`, `2207`, `2208`, `220A`, `2216`
- **Ampere `GA103` / `GA103M` (3, `0xC797`, `SM 8.6`):** Desktop `2414` · Laptop `2420`, `2460`
- **Ampere `GA104` / `GA104M` (18, `0xC797`, `SM 8.6`):** Desktop `2482`, `2484`, `2486`, `2487`, `2488`, `2489`, `248C`, `248D`, `248E`, `24C7`, `24C8`, `24C9` · Laptop `249C`, `249D`, `24A0`, `24DC`, `24DD`, `24E0`
- **Ampere `GA106` / `GA106M` (13, `0xC797`, `SM 8.6`):** Desktop `2501`, `2503`, `2504`, `2507`, `2508`, `2509`, `2544` · Laptop `2520`, `2521`, `2523`, `2560`, `2561`, `2563`
- **Ampere `GA107` / `GA107M` / `GA107BM` (12, `0xC797`, `SM 8.6`):** Desktop `2582`, `2583`, `2584` · Laptop `25A0`, `25A2`, `25A5`, `25AB`, `25AC`, `25E0`, `25E2`, `25E5`, `25EC`
- **Ada Lovelace `AD102` Desktop (5, `0xC997` 3D, `0xC770` Disp, `0xC7B5` CE, `SM 8.9`):** `2682`, `2684`, `2685`, `2687`, `2689`
- **Ada Lovelace `AD103` / `AD103M` (7, `0xC997`, `SM 8.9`):** Desktop `2702`, `2703`, `2704`, `2705`, `2709` · Laptop `2717`, `2757`
- **Ada Lovelace `AD104` / `AD104M` (6, `0xC997`, `SM 8.9`):** Desktop `2782`, `2783`, `2786`, `2788` · Laptop `27A0`, `27E0`
- **Ada Lovelace `AD106` / `AD106M` (6, `0xC997`, `SM 8.9`):** Desktop `2803`, `2805`, `2808` · Laptop `2820`, `2822`, `2860`
- **Ada Lovelace `AD107` / `AD107M` (7, `0xC997`, `SM 8.9`):** Desktop `2882` · Laptop `28A0`, `28A1`, `28A3`, `28E0`, `28E1`, `28E3`

> *Note:* **RTX 3050 A Laptop** (`2822`, `28A3`, `28E3`) is marketed under the RTX 30 name but uses **Ada Lovelace** silicon (`AD106M` / `AD107M`, `SM 8.9`, `0xC997`, `0xC770`).

---

## 2. Firmware Staging (`GSPGA10X.BIN`)

Extract the pinned `r570` (`570.x`) GSP firmware locally on Linux from an official
NVIDIA `570.x` driver package or `linux-firmware` tarball using
[`tools/extract_gsp_firmware.py`](../tools/extract_gsp_firmware.py):

```bash
python3 tools/extract_gsp_firmware.py \
  --archive /path/to/nvidia-570.xx-or-linux-firmware.tar.gz \
  --output-dir /path/to/staging \
  --expected-sha256 <SHA256_OF_GSP_GA10X_BIN> \
  --branch 570
```

Verify the generated SHA-256 manifest, then copy `GSPGA10X.BIN` (and optional
booter binaries if present) to:

- `C:\WINDOWS\SYSTEM\GSPGA10X.BIN`

Run `INSTALL.BAT` from `dist/nv9x/` (stages the 13 package files into
`C:\DRIVERS\NV9X\`, and copies `GSPGA10X.BIN` if placed alongside it), then
install `C:\DRIVERS\NV9X\NV9X.INF` via *Device Manager → Display adapters →
Update Driver → Have Disk...*.

---

## 3. Progressive Bring-Up (`BringupStage=1..7`) & `C:\NV9XBOOT.LOG`

Set `HKLM\Software\NV9X\Display\BringupStage` (`REG_DWORD`) and reboot step by
step. Enable `SerialLog=1` (`REG_DWORD`) to mirror log lines to `COM1` (`0x3F8`).

| Stage | Subsystem Gate | Expected `C:\NV9XBOOT.LOG` Marker | Pass Criteria | Result |
|---:|---|---|---|---|
| 1 | PCI primary VGA claim & `< 4 GB` BAR0/BAR1 | `BringupStage=1 halt after PCI/BAR` | No hang; `BAR0` 16 MB, `BAR1` 256 MB below `4 GB` | [ ] |
| 2 | PAT slot 4 WC (MTRR fallback) | `BringupStage=2 halt after PAT` | `pat_wc_active=1` on BAR1 WC slices, UC tail intact | [ ] |
| 3 | 4 KB `PAGEFIXED` `radix3` FW load | `BringupStage=3 halt after FW_LOAD` | `GSPGA10X.BIN` parsed, `r570` version verified | [ ] |
| 4 | VBIOS FWSEC-FRTS & WPR2 carveout | `BringupStage=4 halt after FWSEC` | `wpr2_lo` non-zero, no timeout | [ ] |
| 5 | GSP-RM `r570` boot & `GSP_INIT_DONE` | `BringupStage=5 halt after GSP_BOOT` | Staging buffer freed; High-VRAM & BAR1 heaps online | [ ] |
| 6 | NVDisplay EDID probe & desktop modeset | `BringupStage=6 halt after DISPLAY` | Stable desktop scanout + hardware cursor (`0xC67A`) | [ ] |
| 7 | Minimal 3D blit/CLUT & MiniVDD hook | `BringupStage=7 FULL ready` | Full Win98 SE desktop + DOS MiniVDD active | [ ] |

Attach `C:\NV9XBOOT.LOG` for every hardware run.

---

## 4. Control Panel (`nv9x.cpl`) & Display Properties (`desk.cpl`)

| Check | Command / Action | Expected Result | Result |
|---|---|---|---|
| Control Panel discovery | *Start → Settings → Control Panel* | Single **"NV9X Graphics"** icon with embedded GPU icon | [ ] |
| Info tip & metadata | Hover / inspect applet | Displays `"NV9X Graphics"` and RTX 30/40-series info tip | [ ] |
| Direct tab jump (numeric) | `control.exe nv9x.cpl,,3` | Opens directly on **`3dfx`** tab | [ ] |
| Direct tab jump (named) | `control.exe nv9x.cpl,,DOS` | Opens directly on **`DOS`** tab | [ ] |
| Standalone launcher | `rundll32.exe nv9x.cpl,Nv9xOpenControlPanel` | Opens 6-tab modal sheet | [ ] |
| `desk.cpl` Advanced tabs | Desktop → *Properties → Settings → Advanced...* | Exact 6 tabs **once** (no duplicates): `NV9X`, `Direct3D`, `OpenGL`, `3dfx`, `PowerVR`, `DOS` | [ ] |
| Telemetry readout | Open **`NV9X`** tab | Shows GPU name, PCI ID, `0xC797`/`0xC997`, `0xC7B5`, VRAM, BAR1, PAT WC, GSP status, active mode | [ ] |
| Live color LUT | Drag Brightness/Contrast/Gamma → *Apply* | Immediate display LUT change via `NV9X_IOCTL_SET_GAMMA_LUT`; *Reset 1.0* restores linear | [ ] |
| Boot log viewer | Click **View `C:\NV9XBOOT.LOG`** | Displays log text in monospace modal dialog | [ ] |
| `SGLHW.INI` sync | Set `PowerVR` region size `64x32` → *Apply* | `C:\WINDOWS\SGLHW.INI` updated to `SW_XRegionSize=64`, `SW_YRegionSize=32` | [ ] |
| Per-tab *Restore Defaults* | Change `PowerVR` + `Direct3D`, click *Restore Defaults* on `PowerVR` | Resets `PowerVR` only; `Direct3D` unchanged | [ ] |
| Live config reload | Edit any setting → *Apply* | `NV9X_IOCTL_RELOAD_CONFIG` increments `config_gen` without reboot | [ ] |
| Standard VGA / Safe Mode | Boot with Standard VGA (`nv9x.vxd` unloaded) | `desk.cpl` hides all 6 NV9X tabs; Control Panel applet shows *Offline / Safe Mode* banner and still saves registry settings | [ ] |

---

## 5. DirectDraw 1–7 & Direct3D 3–8.1 (`NVDD32.DLL`)

| Test | Configuration | Pass Criteria | Result |
|---|---|---|---|
| `dxdiag` DirectDraw | Default (`ReportedVramMB=256`) | All DDRAW spinning-cube / fullscreen / windowed tests pass; VRAM `<= 256 MB` | [ ] |
| `dxdiag` Direct3D 7/8 | Default (`EnableHwTnL=1`) | Hardware T&L HAL detected; DX7/DX8 spinning cube passes cleanly | [ ] |
| `3DMark 2000` | Default + `EnableHwTnL=1` | Helicopter / Adventure Hardware T&L & multitexture scenes render without corruption | [ ] |
| `3DMark 2001 SE` | `EnableHwTnL=1` | Car Chase, Dragothic, Lobby, Nature (ps.1.1 / vs.1.1) pass; zero hangs | [ ] |
| Software T&L fallback | `EnableHwTnL=0` | `3DMark 2000` / `dxdiag` runs cleanly in SW T&L mode | [ ] |
| Legacy VRAM cap | `ReportedVramMB=64` / `128` / `512` | No signed-32-bit VRAM overflow in 1996–2002 games | [ ] |
| Early DX5/DX6 UI alignment | `AltTexelCenter=1` | 2D HUD overlays & fonts align cleanly without 0.5-texel shift | [ ] |

> **Deferred Bare-Metal ABI Bring-Up Items:**
> - `src/vxd/vxd_entry.asm`: map `DIOC_VMHandle` (Win98 VM handle) to a real Win98 process handle/PID token via VMM for multi-process Win32 isolation.
> - `nv9x_d3d_get_driver_info`: replace the preliminary `nv9x_d3d_caps_t` payload with the exact Win98 `D3DHAL_D3DEXTENDEDCAPS` struct layout and add `GUID_GetDriverInfo2` (`D3DCAPS8`) for stock `D3D8.DLL`.

---

## 6. DOS-in-Windows 98 SE (MiniVDD, VBE 1.2–3.0, `VBEAF.DRV`, `GLIDE2X.OVL`)

| Test | Mode / Title | Pass Criteria | Result |
|---|---|---|---|
| VGA Text & Mode 13h | DOS prompt, `320x200x8` | Crisp `9x16`/`8x16` font, `4:3` pillarboxed scaling, smooth `3DAh` retrace | [ ] |
| Mode-X unchained | Classic DOS Mode-X game (`320x240x8`) | Planar latch writes & palette LUT convert cleanly to desktop scanout | [ ] |
| VESA VBE 2.0/3.0 LFB | `640x480x8`, `800x600x16`, `1024x768x32` | `4F00h–4F0Ah` pass; reported VRAM capped at `VbeVramMB` (`32 MB` default) | [ ] |
| VBE 1.2 banked fallback | `EnableVbeLfb=0` | Bank switching via `4F05h` / PM window renders without tearing | [ ] |
| `C:\VBEAF.DRV` | SciTech/Allegro VBE/AF 2.0 test | `InitDriver`, rect fill, BitBlt, color-key blit, HW cursor pass | [ ] |
| DOS Glide 2.x (`GLIDE2X.OVL`) | Watcom extender (`DOS/4GW`, `DOS/32A`, `PMODE/W`, `CauseWay`) | `grSstWinOpen`, triangles, Dual-TMU texturing, `grBufferSwap` pass | [ ] |
| Alt+Tab / Desktop restore | Switch fullscreen DOS ↔ Win98 desktop | Clean focus save/restore; desktop intact | [ ] |
| *Restart in MS-DOS mode* | `WarmDosUnload=1` | Completes within `1500 ms` watchdog; VGA mode `03h` restored cleanly | [ ] |

---

## 7. 3dfx Voodoo2 Glide 2.x & Glide 3.0 (`GLIDE2X.DLL` / `GLIDE3X.DLL`)

| Test | Settings | Pass Criteria | Result |
|---|---|---|---|
| Glide 2.x UI / tile alignment | `BoardType=0` (Voodoo2), `Voodoo2PixelCenterFix=1`, `StripSnapBias=1` | Zero HUD/menu/tile seams caused by Voodoo3 pixel-center drift | [ ] |
| Glide 2.x Dual-TMU game | e.g. *Unreal* (Glide), *Quake* (`glquake` / Glide), *Tomb Raider* | Dual-TMU `grTexCombine`, mipmaps, fog, chromakey, `1.30` gamma boost match Voodoo2 | [ ] |
| Glide 3.0 titles | e.g. *Unreal Tournament* (Glide 3.0), *NFS: High Stakes* | `grVertexLayout`, strip arrays, `grLfbLock` fast BAR1 write & sync readback pass | [ ] |
| Board identity fallback | `BoardType=1` (Voodoo1 Single-TMU) | Legacy Voodoo1-only titles detect single TMU / 6 MB cleanly | [ ] |

---

## 8. PowerVR Series 1 SGL (`SGL.DLL` + `SGLHW.INI`)

| Title / Test | Settings | Pass Criteria | Result |
|---|---|---|---|
| *Unreal* (PowerVR SGL) | `HwProfile=0` (PCX2), `FullRGBGouraud=0` | Opaque/punch-through/translucent sorting & fog render cleanly | [ ] |
| *POD 2.0* | `C:\WINDOWS\SGLHW.INI` `32x32` and `64x32` | No divide-by-zero reading `sglhw.ini`; smooth racing framerate | [ ] |
| *MDK* (PowerVR) | `EnableShadowVolumes=1` | Two-sided stencil shadow volumes & light volumes render accurately | [ ] |
| PowerVR MiniGL / Gouraud | Toggle `FullRGBGouraud=0` vs `1` | Authentic PCX2 intensity shading vs full RGB Gouraud verified | [ ] |

---

## 9. OpenGL 1.5 / 2.1 WGL ICD (`NVGL9X.DLL`)

| Title / Test | Settings | Pass Criteria | Result |
|---|---|---|---|
| *Quake II* | `LimitExtensions4KB=1`, `MaxGlVersion=0` (`2.1`) | Zero `GL_EXTENSIONS` buffer-overflow crash; `GL_ARB_multitexture` & S3TC present | [ ] |
| *Quake III Arena* | Default (`VSyncMode=0`) | Stable high-FPS rendering; `r_swapInterval` (`wglSwapIntervalEXT`) respected | [ ] |
| *Half-Life* (OpenGL) | `LimitExtensions4KB=1` | Clean launch, weapon/UI depth precision, alt-tab survival | [ ] |
| Legacy version clamp | `MaxGlVersion=1` (`1.5`) vs `2` (Full Mesa) | `glGetString(GL_VERSION)` reports `1.5.0 NV9X` vs full Mesa 24.3 string | [ ] |
| VSync override | `VSyncMode=2` (Always Off) | `wglSwapIntervalEXT(1)` clamped to `0`; `0xC7B5` present copy clean | [ ] |

---

## 10. Package Release Integrity Summary

Run on the build host before imaging any hardware test drive:

```bash
make all && ctest --test-dir build --output-on-failure && python3 -m unittest discover -s tests -p "test_*.py" -v
```

Expected: 13 artifacts in `dist/nv9x/` (`NV9X.VXD`, `NV9X.DRV`, `NVDD32.DLL`,
`NVGL9X.DLL`, `SGL.DLL`, `SGLHW.INI`, `VBEAF.DRV`, `GLIDE2X.OVL`, `GLIDE2X.DLL`,
`GLIDE3X.DLL`, `NV9X.CPL`, `NV9X.INF`, `INSTALL.BAT`), zero `*.bin` blobs in git
or `dist/nv9x/`, zero Ring-0 x87 instructions in `NV9X.VXD`, all C and Python
tests passing.
