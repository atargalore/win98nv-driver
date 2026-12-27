BUILD_DIR     ?= build
DIST_DIR      ?= dist/nv9x
WATCOM        ?= /home/antigravity/.local/opt/watcom
MINGW_CC      ?= i686-w64-mingw32-gcc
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

# Milestone build targets — populated by Tasks 5, 8, 12, 13, 14, 15, and 16.
m1: host dist-dir
	@echo "[m1] Host build complete (NV9X.VXD / NV9X.DRV / NV9X.INF added in Task 5)."

m2: m1
	@echo "[m2] Milestone 2 target placeholder (VBEAF.DRV added in Task 8)."

m3: m1
	@echo "[m3] Milestone 3 target placeholder (NVDD32.DLL added in Task 12)."

glide: m3
	@echo "[glide] Glide target placeholder (GLIDE2X/3X added in Task 13)."

pvr: m3
	@echo "[pvr] PowerVR target placeholder (SGL.DLL added in Task 14)."

gl: m1
	@echo "[gl] OpenGL target placeholder (NVGL9X.DLL added in Task 15)."

cpl: m1
	@echo "[cpl] Control Panel target placeholder (NV9X.CPL added in Task 16)."

clean:
	rm -rf $(BUILD_DIR) $(DIST_DIR)
