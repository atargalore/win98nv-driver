#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Automate Meson cross-build of pinned Mesa 24.3.x Gallium nvc0 (C/C++ only:
# 0x170 Ampere GA102 + 0x190 Ada AD10x, zero Rust/NAK/Vulkan/LLVM) targeting
# Win98 SE 32-bit x86 (i686-w64-mingw32) against src/gl/nvgl9x_winsys.[ch].
#
# Note: `make gl` builds the standalone offline-working dist/nv9x/NVGL9X.DLL
# without downloading Mesa. Run this script when supplying a local Mesa 24.3.x
# source tree to compile the full Gallium nvc0 ICD backend against nv9x_gl_winsys.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MESA_DIR="${MESA_DIR:-}"
BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build/mesa-nvc0}"
OUT_DIR="${OUT_DIR:-${REPO_ROOT}/dist/nv9x}"
DRY_RUN=0

usage() {
    cat <<'EOF'
Usage: scripts/build_mesa_nvc0.sh [OPTIONS] [MESA_SOURCE_DIR]

Cross-build Mesa 24.3.x Gallium nouveau/nvc0 (0x170 Ampere + 0x190 Ada,
C/C++ only, no Rust/NAK/Vulkan/LLVM) for Windows 98 SE (i686-w64-mingw32)
against NV9X's thin winsys bridge (src/gl/nvgl9x_winsys.c).

Options:
  --mesa-dir <dir>   Path to an extracted Mesa 24.3.x source tree (env: MESA_DIR)
  --build-dir <dir>  Meson build directory (default: build/mesa-nvc0)
  --out-dir <dir>    Staging directory for built artifacts (default: dist/nv9x)
  --dry-run          Print the generated cross-file and Meson command and exit 0
  -h, --help         Show this help text and exit 0

Prerequisites:
  - Mesa 24.3.x source tarball unpacked locally (e.g. mesa-24.3.4)
  - i686-w64-mingw32-gcc / i686-w64-mingw32-g++ / i686-w64-mingw32-windres
  - meson, ninja, python3-mako

Note:
  To build the standalone offline NVGL9X.DLL WGL ICD without Mesa sources,
  run: make gl
EOF
}

while (( $# > 0 )); do
    case "$1" in
        -h|--help)
            usage
            exit 0
            ;;
        --mesa-dir)
            if (( $# < 2 )); then
                echo "ERROR: --mesa-dir requires a directory path" >&2
                exit 2
            fi
            MESA_DIR="$2"
            shift 2
            ;;
        --build-dir)
            if (( $# < 2 )); then
                echo "ERROR: --build-dir requires a directory path" >&2
                exit 2
            fi
            BUILD_DIR="$2"
            shift 2
            ;;
        --out-dir)
            if (( $# < 2 )); then
                echo "ERROR: --out-dir requires a directory path" >&2
                exit 2
            fi
            OUT_DIR="$2"
            shift 2
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --)
            shift
            break
            ;;
        -*)
            echo "ERROR: Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
        *)
            if [[ -z "${MESA_DIR}" ]]; then
                MESA_DIR="$1"
                shift
            else
                echo "ERROR: Unexpected extra argument: $1" >&2
                exit 2
            fi
            ;;
    esac
done

if [[ -z "${MESA_DIR}" ]]; then
    echo "ERROR: No Mesa 24.3.x source directory supplied." >&2
    echo "Pass --mesa-dir <path> (or set MESA_DIR=<path>)." >&2
    echo "To build the standalone offline NVGL9X.DLL without Mesa sources, run: make gl" >&2
    exit 1
fi

if [[ ! -d "${MESA_DIR}" || ! -f "${MESA_DIR}/meson.build" ]]; then
    echo "ERROR: '${MESA_DIR}' does not look like a Mesa source tree (missing meson.build)." >&2
    echo "Unpack a Mesa 24.3.x tarball and re-run with --mesa-dir <mesa-24.3.x>." >&2
    exit 1
fi

if [[ -f "${MESA_DIR}/VERSION" ]]; then
    mesa_ver="$(tr -d '[:space:]' < "${MESA_DIR}/VERSION")"
    if [[ "${mesa_ver}" != 24.3.* ]]; then
        echo "WARNING: Expected pinned Mesa 24.3.x (found '${mesa_ver}'). Continuing." >&2
    fi
fi

REQUIRED_TOOLS=(
    i686-w64-mingw32-gcc
    i686-w64-mingw32-g++
    i686-w64-mingw32-ar
    i686-w64-mingw32-strip
    meson
    ninja
)
if (( DRY_RUN == 0 )); then
    for tool in "${REQUIRED_TOOLS[@]}"; do
        if ! command -v "${tool}" >/dev/null 2>&1; then
            echo "ERROR: Required tool not found in PATH: ${tool}" >&2
            echo "Run 'make toolchain' to install cross-build prerequisites." >&2
            exit 1
        fi
    done
fi

CROSS_FILE="${BUILD_DIR}/mingw32-nv9x.cross"
MESON_ARGS=(
    setup "${BUILD_DIR}" "${MESA_DIR}"
    --cross-file="${CROSS_FILE}"
    -Dbuildtype=release
    -Dplatforms=windows
    -Dgallium-drivers=nouveau
    -Dvulkan-drivers=
    -Dllvm=disabled
    -Dopengl=true
    -Dgles1=disabled
    -Dgles2=disabled
    -Dglx=disabled
    -Degl=disabled
    -Dgbm=disabled
    -Dgallium-rusticl=false
    -Dintel-clc=disabled
    -Dshared-glapi=disabled
    -Dvideo-codecs=
    "-Dc_args=-I${REPO_ROOT}/include -I${REPO_ROOT}/src/gl -DNV9X_MESA_NVC0_WINSYS=1 -DNV9X_NVC0_AMPERE_ADA=1"
    "-Dcpp_args=-I${REPO_ROOT}/include -I${REPO_ROOT}/src/gl -DNV9X_MESA_NVC0_WINSYS=1 -DNV9X_NVC0_AMPERE_ADA=1"
)

read -r -d '' CROSS_CONTENT <<'EOF' || true
[binaries]
c = 'i686-w64-mingw32-gcc'
cpp = 'i686-w64-mingw32-g++'
ar = 'i686-w64-mingw32-ar'
strip = 'i686-w64-mingw32-strip'
windres = 'i686-w64-mingw32-windres'
pkgconfig = 'false'

[host_machine]
system = 'windows'
cpu_family = 'x86'
cpu = 'i686'
endian = 'little'

[built-in options]
c_link_args = ['-static-libgcc']
cpp_link_args = ['-static-libgcc', '-static-libstdc++']
EOF

if (( DRY_RUN == 1 )); then
    echo "[dry-run] Cross file (${CROSS_FILE}):"
    printf '%s\n' "${CROSS_CONTENT}"
    echo "[dry-run] Meson command:"
    printf 'meson %s\n' "${MESON_ARGS[*]}"
    exit 0
fi

mkdir -p "${BUILD_DIR}" "${OUT_DIR}"
printf '%s\n' "${CROSS_CONTENT}" > "${CROSS_FILE}"

echo "[mesa-nvc0] Configuring Mesa 24.3.x nvc0 (0x170 Ampere + 0x190 Ada, C/C++ only) ..."
meson "${MESON_ARGS[@]}"

echo "[mesa-nvc0] Building Gallium nouveau/nvc0 ..."
ninja -C "${BUILD_DIR}"

echo "[mesa-nvc0] Mesa nvc0 build complete; link resulting libgallium_wgl / stw_icd objects against ${REPO_ROOT}/src/gl/nvgl9x_winsys.c to produce Mesa-backed ${OUT_DIR}/NVGL9X.DLL."
