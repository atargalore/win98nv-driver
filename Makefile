BUILD_DIR     ?= build
DIST_DIR      ?= dist/nv9x
WATCOM        ?= /home/antigravity/.local/opt/watcom
MINGW_CC      ?= i686-w64-mingw32-gcc
MINGW_STRIP   ?= i686-w64-mingw32-strip
MINGW_WINDRES ?= i686-w64-mingw32-windres
NASM          ?= nasm

export WATCOM

.PHONY: all toolchain configure host test m1 m2 m3 glide pvr gl cpl dist-dir clean

all: host m1 m2 m3 glide pvr gl cpl

toolchain:
	bash scripts/setup_toolchain.sh

configure:
	cmake -B $(BUILD_DIR) -G Ninja

host: configure
	cmake --build $(BUILD_DIR)

test: host
	ctest --test-dir $(BUILD_DIR) --output-on-failure

dist-dir:
	mkdir -p $(DIST_DIR)

# Open Watcom v2 toolchain binaries
WCC386 ?= $(WATCOM)/binl64/wcc386
WCC16  ?= $(WATCOM)/binl64/wcc
WASM   ?= $(WATCOM)/binl64/wasm
WLINK  ?= $(WATCOM)/binl64/wlink

OW_OBJ_DIR := $(BUILD_DIR)/ow

VXD_SRCS := \
	src/common/nv9x_config.c \
	src/vxd/pci_bar_pat.c \
	src/vxd/vram_vmm.c \
	src/vxd/gsp_radix3.c \
	src/vxd/gsp_boot_rpc.c \
	src/vxd/nvdisplay.c \
	src/vxd/dos_3d_blit.c \
	src/vxd/minivdd_vga.c \
	src/vxd/vbe30.c \
	src/vxd/vxd_main.c

VXD_OBJS := $(patsubst %.c,$(OW_OBJ_DIR)/%.obj,$(notdir $(VXD_SRCS))) $(OW_OBJ_DIR)/vxd_entry.obj $(OW_OBJ_DIR)/vbe_pm16.obj

DRV16_OBJS := $(OW_OBJ_DIR)/nv9x_drv.obj $(OW_OBJ_DIR)/drv16_entry.obj

VXD_CFLAGS := -3s -s -zl -zdp -wx -fpc -i=$(WATCOM)/h -i=include -i=src/vxd
DRV16_CFLAGS := -zu -bt=windows -ml -s -zl -wx -i=$(WATCOM)/h -i=include -i=src/drv16

# Milestone build targets — populated by Tasks 5, 8, 12, 13, 14, 15, and 16.
m1: host dist-dir $(DIST_DIR)/NV9X.VXD $(DIST_DIR)/NV9X.DRV $(DIST_DIR)/NV9X.INF $(DIST_DIR)/INSTALL.BAT
	@echo "[m1] Built NV9X.VXD, NV9X.DRV, NV9X.INF, and INSTALL.BAT under $(DIST_DIR)."

$(OW_OBJ_DIR):
	mkdir -p $(OW_OBJ_DIR)

$(OW_OBJ_DIR)/nv9x_config.obj: src/common/nv9x_config.c include/nv9x_config.h include/nv9x_pci_ids.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/pci_bar_pat.obj: src/vxd/pci_bar_pat.c src/vxd/vxd_platform.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/vram_vmm.obj: src/vxd/vram_vmm.c src/vxd/vxd_platform.h include/nv9x_pushbuf.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/gsp_radix3.obj: src/vxd/gsp_radix3.c src/vxd/vxd_platform.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/gsp_boot_rpc.obj: src/vxd/gsp_boot_rpc.c src/vxd/vxd_platform.h include/nv9x_pushbuf.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/nvdisplay.obj: src/vxd/nvdisplay.c src/vxd/vxd_platform.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/dos_3d_blit.obj: src/vxd/dos_3d_blit.c src/vxd/vxd_platform.h include/nv9x_pushbuf.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/minivdd_vga.obj: src/vxd/minivdd_vga.c src/vxd/vxd_platform.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/vbe30.obj: src/vxd/vbe30.c src/vxd/vxd_platform.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/vxd_main.obj: src/vxd/vxd_main.c src/vxd/vxd_platform.h | $(OW_OBJ_DIR)
	$(WCC386) $(VXD_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/vxd_entry.obj: src/vxd/vxd_entry.asm | $(OW_OBJ_DIR)
	$(WASM) -3p -mf -zq -fo=$@ $<

$(OW_OBJ_DIR)/vbe_pm16.obj: src/vxd/vbe_pm16.asm | $(OW_OBJ_DIR)
	$(NASM) -f obj -DNV9X_OMF -o $@ $<

$(DIST_DIR)/NV9X.VXD: $(VXD_OBJS) | dist-dir
	@printf '%s\n' \
		'format windows vxd' \
		'name $@' \
		'option nodefaultlibs' \
		'option map=$(OW_OBJ_DIR)/nv9x_vxd.map' \
		'export NV9X_DDB.1' \
		'library $(WATCOM)/lib386/dos/clib3s.lib' \
		> $(OW_OBJ_DIR)/nv9x_vxd.lnk
	@for obj in $(VXD_OBJS); do echo "file $$obj" >> $(OW_OBJ_DIR)/nv9x_vxd.lnk; done
	$(WLINK) @$(OW_OBJ_DIR)/nv9x_vxd.lnk

$(OW_OBJ_DIR)/nv9x_drv.obj: src/drv16/nv9x_drv.c src/drv16/nv9x_drv.h include/nv9x_abi.h include/nv9x_pci_ids.h | $(OW_OBJ_DIR)
	$(WCC16) $(DRV16_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/drv16_entry.obj: src/drv16/drv16_entry.asm | $(OW_OBJ_DIR)
	$(WASM) -2p -ml -zq -fo=$@ $<

$(DIST_DIR)/NV9X.DRV: $(DRV16_OBJS) src/drv16/nv9x_drv.def | dist-dir
	@printf '%s\n' \
		'format windows dll' \
		'name $@' \
		'option nodefaultlibs' \
		"option description 'NV9X Windows 98 SE 16-bit Display Driver'" \
		'option heapsize=4096' \
		"segment '_DATA' fixed" \
		"segment '_BSS' fixed" \
		'option map=$(OW_OBJ_DIR)/nv9x_drv.map' \
		'export ENABLE.1' \
		'export DISABLE.2' \
		'export BITBLT.3' \
		'export CONTROL.4' \
		'export SETCURSOR.5' \
		'export MOVECURSOR.6' \
		'export ENUMDFONTS.7' \
		'export GETDRIVERINFO.8' \
		> $(OW_OBJ_DIR)/nv9x_drv.lnk
	@for obj in $(DRV16_OBJS); do echo "file $$obj" >> $(OW_OBJ_DIR)/nv9x_drv.lnk; done
	$(WLINK) @$(OW_OBJ_DIR)/nv9x_drv.lnk

$(DIST_DIR)/NV9X.INF: inf/nv9x.inf | dist-dir
	cp $< $@

$(DIST_DIR)/INSTALL.BAT: inf/install.bat | dist-dir
	cp $< $@

VBEAF_OBJS := $(OW_OBJ_DIR)/vbeaf_hdr.obj $(OW_OBJ_DIR)/vbeaf_drv.obj
VBEAF_CFLAGS := -3s -s -zl -wx -fpc -i=$(WATCOM)/h -i=include -i=src/vxd -i=src/dos

$(OW_OBJ_DIR)/vbeaf_hdr.obj: src/dos/vbeaf_hdr.asm | $(OW_OBJ_DIR)
	$(NASM) -f obj -o $@ $<

$(OW_OBJ_DIR)/vbeaf_drv.obj: src/dos/vbeaf_drv.c src/dos/vbeaf_drv.h include/nv9x_abi.h include/nv9x_pci_ids.h include/nv9x_pushbuf.h src/vxd/vxd_platform.h | $(OW_OBJ_DIR)
	$(WCC386) $(VBEAF_CFLAGS) -fo=$@ $<

$(DIST_DIR)/VBEAF.DRV: $(VBEAF_OBJS) | dist-dir
	@printf '%s\n' \
		'format raw bin' \
		'name $@' \
		'option nodefaultlibs' \
		'option offset=0' \
		'option start=nv9x_vbeaf_hdr_start' \
		'option map=$(OW_OBJ_DIR)/vbeaf_drv.map' \
		'order clname CODE segment _HDR segment _TEXT clname DATA segment _DATA segment CONST segment CONST2 clname BSS segment _BSS' \
		> $(OW_OBJ_DIR)/vbeaf_drv.lnk
	@for obj in $(VBEAF_OBJS); do echo "file $$obj" >> $(OW_OBJ_DIR)/vbeaf_drv.lnk; done
	$(WLINK) @$(OW_OBJ_DIR)/vbeaf_drv.lnk
	@python3 -c 'import struct, sys; p = sys.argv[1]; d = bytearray(open(p, "rb").read()); d[0xE0:0xE4] = b"\0\0\0\0"; s = sum(struct.unpack_from("<80I", d, 0)) & 0xFFFFFFFF; struct.pack_into("<I", d, 0xE0, (-s) & 0xFFFFFFFF); open(p, "wb").write(d)' $@

m2: m1 $(DIST_DIR)/VBEAF.DRV
	@echo "[m2] Built VBEAF.DRV under $(DIST_DIR)."

DD32_SRCS := \
	src/common/nv9x_config.c \
	src/dd32/ddraw_hal.c \
	src/dd32/d3d_vb_ring.c \
	src/dd32/d3d_hal_dp2.c \
	src/dd32/sm8x_frontend.c \
	src/dd32/sm8x_encode.c

DD32_CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -Isrc/dd32
DD32_LDFLAGS := -shared -static-libgcc -Wl,--image-base,0xB0000000,--disable-dynamicbase,--enable-stdcall-fixup,--kill-at

$(DIST_DIR)/NVDD32.DLL: $(DD32_SRCS) src/dd32/nvdd32.def host | dist-dir
	$(MINGW_CC) $(DD32_CFLAGS) $(DD32_SRCS) src/dd32/nvdd32.def -o $@ $(DD32_LDFLAGS)
	$(MINGW_STRIP) --strip-debug $@
	$(BUILD_DIR)/tools/makeshared $@

m3: host m1 $(DIST_DIR)/NVDD32.DLL
	@echo "[m3] Built NVDD32.DLL under $(DIST_DIR) (ImageBase 0xB0000000, shared .text/.nvshrd)."

GLIDE_SHARED_SRCS := \
	src/common/nv9x_config.c \
	src/dd32/sm8x_frontend.c \
	src/dd32/sm8x_encode.c \
	src/glide/glide_core.c

GLIDE_CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -Isrc/dd32 -Isrc/glide
GLIDE_LDFLAGS := -shared -static-libgcc -Wl,--enable-stdcall-fixup,--kill-at

$(DIST_DIR)/GLIDE2X.DLL: $(GLIDE_SHARED_SRCS) src/glide/glide2x_win32.c src/glide/glide2x.def | dist-dir
	$(MINGW_CC) $(GLIDE_CFLAGS) $(GLIDE_SHARED_SRCS) src/glide/glide2x_win32.c src/glide/glide2x.def -o $@ $(GLIDE_LDFLAGS)

$(DIST_DIR)/GLIDE3X.DLL: $(GLIDE_SHARED_SRCS) src/glide/glide3x_win32.c src/glide/glide3x.def | dist-dir
	$(MINGW_CC) $(GLIDE_CFLAGS) $(GLIDE_SHARED_SRCS) src/glide/glide3x_win32.c src/glide/glide3x.def -o $@ $(GLIDE_LDFLAGS)

GLIDE_OVL_CFLAGS := -3s -s -zl -wx -fpc -i=$(WATCOM)/h -i=include -i=src/dd32 -i=src/glide
GLIDE_OVL_OBJS := \
	$(OW_OBJ_DIR)/glide_nv9x_config.obj \
	$(OW_OBJ_DIR)/glide_sm8x_frontend.obj \
	$(OW_OBJ_DIR)/glide_sm8x_encode.obj \
	$(OW_OBJ_DIR)/glide_core.obj \
	$(OW_OBJ_DIR)/glide2x_dos.obj

$(OW_OBJ_DIR)/glide_nv9x_config.obj: src/common/nv9x_config.c include/nv9x_config.h include/nv9x_pci_ids.h | $(OW_OBJ_DIR)
	$(WCC386) $(GLIDE_OVL_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/glide_sm8x_frontend.obj: src/dd32/sm8x_frontend.c src/dd32/sm8x_ir.h | $(OW_OBJ_DIR)
	$(WCC386) $(GLIDE_OVL_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/glide_sm8x_encode.obj: src/dd32/sm8x_encode.c src/dd32/sm8x_ir.h | $(OW_OBJ_DIR)
	$(WCC386) $(GLIDE_OVL_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/glide_core.obj: src/glide/glide_core.c src/glide/glide_core.h src/dd32/sm8x_ir.h | $(OW_OBJ_DIR)
	$(WCC386) $(GLIDE_OVL_CFLAGS) -fo=$@ $<

$(OW_OBJ_DIR)/glide2x_dos.obj: src/glide/glide2x_dos.c src/glide/glide_core.h | $(OW_OBJ_DIR)
	$(WCC386) $(GLIDE_OVL_CFLAGS) -fo=$@ $<

$(DIST_DIR)/GLIDE2X.OVL: $(GLIDE_OVL_OBJS) | dist-dir
	@printf '%s\n' \
		'format os2 le dll' \
		'name $@' \
		'option nodefaultlibs' \
		'option map=$(OW_OBJ_DIR)/glide2x_ovl.map' \
		'file $(WATCOM)/lib386/dos/dllstrts.obj' \
		'library $(WATCOM)/lib386/dos/clib3s.lib' \
		'export grGlideInit=_grGlideInit' \
		'export grGlideShutdown=_grGlideShutdown' \
		'export grSstQueryHardware=_grSstQueryHardware' \
		'export grSstSelect=_grSstSelect' \
		'export grSstWinOpen=_grSstWinOpen' \
		'export grSstWinClose=_grSstWinClose' \
		'export grBufferClear=_grBufferClear' \
		'export grBufferSwap=_grBufferSwap' \
		'export grDrawTriangle=_grDrawTriangle' \
		'export grColorCombine=_grColorCombine' \
		'export grAlphaCombine=_grAlphaCombine' \
		'export grTexCombine=_grTexCombine' \
		'export grTexDownloadMipMap=_grTexDownloadMipMap' \
		'export grTexDownloadTable=_grTexDownloadTable' \
		'export grTexSource=_grTexSource' \
		'export grFogMode=_grFogMode' \
		'export grFogColorValue=_grFogColorValue' \
		'export grFogTable=_grFogTable' \
		'export grChromakeyMode=_grChromakeyMode' \
		'export grChromakeyValue=_grChromakeyValue' \
		'export grGammaCorrectionValue=_grGammaCorrectionValue' \
		'export grLfbLock=_grLfbLock' \
		'export grLfbUnlock=_grLfbUnlock' \
		> $(OW_OBJ_DIR)/glide2x_ovl.lnk
	@for obj in $(GLIDE_OVL_OBJS); do echo "file $$obj" >> $(OW_OBJ_DIR)/glide2x_ovl.lnk; done
	$(WLINK) @$(OW_OBJ_DIR)/glide2x_ovl.lnk

glide: m3 $(DIST_DIR)/GLIDE2X.DLL $(DIST_DIR)/GLIDE3X.DLL $(DIST_DIR)/GLIDE2X.OVL
	@echo "[glide] Built GLIDE2X.DLL, GLIDE3X.DLL, and GLIDE2X.OVL under $(DIST_DIR)."

PVR_SRCS := \
	src/common/nv9x_config.c \
	src/dd32/sm8x_frontend.c \
	src/dd32/sm8x_encode.c \
	src/pvr/sgl_ini.c \
	src/pvr/sgl_nv9x_backend.c \
	src/pvr/sgl_frontend.c

PVR_CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -Isrc/dd32 -Isrc/pvr
PVR_LDFLAGS := -shared -static-libgcc

$(DIST_DIR)/SGL.DLL: $(PVR_SRCS) src/pvr/pvr_internal.h src/pvr/sgl_exports.def | dist-dir
	$(MINGW_CC) $(PVR_CFLAGS) $(PVR_SRCS) src/pvr/sgl_exports.def -o $@ $(PVR_LDFLAGS)

$(DIST_DIR)/SGLHW.INI: src/common/nv9x_config.c include/nv9x_config.h include/nv9x_pci_ids.h | dist-dir
	@mkdir -p $(BUILD_DIR)
	@printf '%s\n' \
		'#include <stdio.h>' \
		'#include "nv9x_config.h"' \
		'int main(void) {' \
		'    nv9x_config_t cfg;' \
		'    char buf[256];' \
		'    size_t n;' \
		'    nv9x_config_init_defaults(&cfg);' \
		'    n = nv9x_config_format_sglhw_ini(&cfg, buf, sizeof(buf));' \
		'    if (n >= sizeof(buf) || fwrite(buf, 1, n, stdout) != n) return 1;' \
		'    return 0;' \
		'}' \
		| cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -x c - src/common/nv9x_config.c -o $(BUILD_DIR)/gen_sglhw_ini
	$(BUILD_DIR)/gen_sglhw_ini > $@

pvr: m3 $(DIST_DIR)/SGL.DLL $(DIST_DIR)/SGLHW.INI
	@echo "[pvr] Built SGL.DLL (142 alphabetical exports) and SGLHW.INI under $(DIST_DIR)."

GL_SRCS := \
	src/common/nv9x_config.c \
	src/gl/nvgl9x_winsys.c \
	src/gl/nvgl9x_icd.c

GL_CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -Isrc/gl
GL_LDFLAGS := -shared -static-libgcc -Wl,--enable-stdcall-fixup,--kill-at

$(DIST_DIR)/NVGL9X.DLL: $(GL_SRCS) src/gl/nvgl9x_winsys.h src/gl/nvgl9x.def | dist-dir
	$(MINGW_CC) $(GL_CFLAGS) $(GL_SRCS) src/gl/nvgl9x.def -o $@ $(GL_LDFLAGS)

gl: m1 $(DIST_DIR)/NVGL9X.DLL
	@echo "[gl] Built NVGL9X.DLL (12 Drv* WGL ICD exports) under $(DIST_DIR)."

CPL_DIR     := $(BUILD_DIR)/cpl
CPL_ICO     := $(CPL_DIR)/nv9x_cpl.ico
CPL_RES_OBJ := $(CPL_DIR)/nv9x_cpl_res.o
CPL_SRCS    := \
	src/common/nv9x_config.c \
	src/cpl/nv9x_cpl_pages.c \
	src/cpl/nv9x_cpl_main.c
CPL_CFLAGS  := -std=c11 -O2 -Wall -Wextra -Werror -DWINVER=0x0410 -D_WIN32_WINNT=0x0410 -D_WIN32_IE=0x0400 -Iinclude -Isrc/cpl
CPL_LDFLAGS := -shared -static-libgcc -Wl,--enable-stdcall-fixup,--kill-at -lcomctl32 -ladvapi32 -lgdi32 -luser32 -lkernel32 -lm

$(CPL_DIR):
	mkdir -p $(CPL_DIR)

$(CPL_ICO): | $(CPL_DIR)
	@printf '%s\n' \
		'import struct, sys' \
		'def mk_bmp(sz):' \
		'    px = bytearray()' \
		'    row_b = ((sz + 31) // 32) * 4' \
		'    mask = b"\x00" * (row_b * sz)' \
		'    pad = max(2, sz // 8)' \
		'    for y in range(sz):' \
		'        iy = sz - 1 - y' \
		'        for x in range(sz):' \
		'            b = (iy in (0, sz - 1)) or (x in (0, sz - 1))' \
		'            die = (pad <= x < sz - pad) and (pad <= iy < sz - pad)' \
		'            stripe = die and (((x + iy) % max(3, sz // 4) == 0) or (x < pad + max(1, sz // 8)))' \
		'            if b: px += bytes((0x18, 0x18, 0x18, 0xFF))' \
		'            elif stripe: px += bytes((0x00, 0xB9, 0x76, 0xFF))' \
		'            elif die: px += bytes((0x20, 0x38, 0x26, 0xFF))' \
		'            else: px += bytes((0x30, 0x30, 0x34, 0xFF))' \
		'    hdr = struct.pack("<IIIHHIIIIII", 40, sz, sz * 2, 1, 32, 0, len(px) + len(mask), 0, 0, 0, 0)' \
		'    return hdr + px + mask' \
		'imgs = [(32, mk_bmp(32)), (16, mk_bmp(16))]' \
		'out = bytearray(struct.pack("<HHH", 0, 1, len(imgs)))' \
		'off = 6 + 16 * len(imgs)' \
		'for sz, blob in imgs:' \
		'    out += struct.pack("<BBBBHHII", sz, sz, 0, 0, 1, 32, len(blob), off)' \
		'    off += len(blob)' \
		'for _, blob in imgs:' \
		'    out += blob' \
		'open(sys.argv[1], "wb").write(out)' \
		| python3 - $@

$(CPL_RES_OBJ): src/cpl/nv9x_cpl.rc src/cpl/nv9x_cpl.h $(CPL_ICO) | $(CPL_DIR)
	$(MINGW_WINDRES) -Iinclude -Isrc/cpl -I$(CPL_DIR) -O coff $< -o $@

$(DIST_DIR)/NV9X.CPL: $(CPL_SRCS) src/cpl/nv9x_cpl.h src/cpl/nv9x_cpl.def $(CPL_RES_OBJ) | dist-dir
	$(MINGW_CC) $(CPL_CFLAGS) $(CPL_SRCS) $(CPL_RES_OBJ) src/cpl/nv9x_cpl.def -o $@ $(CPL_LDFLAGS)

cpl: m1 $(DIST_DIR)/NV9X.CPL
	@echo "[cpl] Built NV9X.CPL (6 exports, embedded icon + 6 property sheet dialogs) under $(DIST_DIR)."

clean:
	rm -rf $(BUILD_DIR) $(DIST_DIR)
