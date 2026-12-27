#!/usr/bin/env bash
set -euo pipefail

WATCOM_DIR="${WATCOM_DIR:-/home/antigravity/.local/opt/watcom}"
OW_DEFAULT_URL="https://github.com/open-watcom/open-watcom-v2/releases/download/Last-CI-build/ow-snapshot.tar.xz"
APT_PACKAGES=(
    gcc-mingw-w64-i686
    g++-mingw-w64-i686
    binutils-mingw-w64-i686
    nasm
    qemu-system-x86
    meson
    python3-mako
    xz-utils
)

missing_pkgs=()
for pkg in "${APT_PACKAGES[@]}"; do
    if ! dpkg -s "${pkg}" >/dev/null 2>&1; then
        missing_pkgs+=("${pkg}")
    fi
done

if (( ${#missing_pkgs[@]} > 0 )); then
    echo "Installing missing packages: ${missing_pkgs[*]}"
    sudo apt-get update
    sudo DEBIAN_FRONTEND=noninteractive apt-get install -y "${missing_pkgs[@]}"
else
    echo "All apt toolchain packages are already installed."
fi

if [[ -x "${WATCOM_DIR}/binl64/wcc386" ]]; then
    echo "Open Watcom v2 already installed at ${WATCOM_DIR}; skipping download."
    exit 0
fi

ow_url="${OW_SNAPSHOT_URL:-${OW_DEFAULT_URL}}"
if command -v gh >/dev/null 2>&1; then
    detected_url="$(gh api repos/open-watcom/open-watcom-v2/releases --jq '.[0].assets[] | select(.name=="ow-snapshot.tar.xz") | .browser_download_url' 2>/dev/null || true)"
    if [[ -n "${detected_url}" ]]; then
        ow_url="${detected_url}"
    fi
fi

tmpdir="$(mktemp -d)"
trap 'rm -rf "${tmpdir}"' EXIT

archive="${tmpdir}/ow-snapshot.tar.xz"
echo "Downloading Open Watcom v2 from ${ow_url} ..."
curl -fsSL --retry 3 --retry-delay 2 -o "${archive}" "${ow_url}"

mkdir -p "${tmpdir}/extract"
echo "Unpacking Open Watcom v2 into ${WATCOM_DIR} ..."
tar -xJf "${archive}" -C "${tmpdir}/extract"

mkdir -p "$(dirname "${WATCOM_DIR}")"
rm -rf "${WATCOM_DIR}"

if [[ -x "${tmpdir}/extract/binl64/wcc386" ]]; then
    mv "${tmpdir}/extract" "${WATCOM_DIR}"
else
    inner_dir="$(find "${tmpdir}/extract" -mindepth 1 -maxdepth 2 -type f -path '*/binl64/wcc386' -printf '%h\n' | head -n 1 || true)"
    if [[ -z "${inner_dir}" ]]; then
        echo "ERROR: unpacked ow-snapshot.tar.xz did not contain binl64/wcc386" >&2
        exit 1
    fi
    mv "$(dirname "${inner_dir}")" "${WATCOM_DIR}"
fi

chmod +x "${WATCOM_DIR}/binl64/"* 2>/dev/null || true
if [[ ! -x "${WATCOM_DIR}/binl64/wcc386" ]]; then
    echo "ERROR: ${WATCOM_DIR}/binl64/wcc386 is missing or not executable after install" >&2
    exit 1
fi

echo "Open Watcom v2 installed at ${WATCOM_DIR}."
