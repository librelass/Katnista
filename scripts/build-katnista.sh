#!/usr/bin/env bash
# Single-command reproducible Stage 0 baseline build of Katnista (Linux x86-64 only)
# Targets strict baseline x86-64 (no AVX, AVX2, AVX-512, FMA, or -ffast-math).

set -euo pipefail

if [[ "$(uname -s)" != "Linux" ]] || [[ "$(uname -m)" != "x86_64" ]]; then
  echo "ERROR: Katnista supports Linux x86_64 only." >&2
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
CARLA_PREFIX="${APP_DIR}/deps/carla-prefix"
BUILD_DIR="${APP_DIR}/build"
STAGE_DIR="${APP_DIR}/stage"

if [[ ! -f "${CARLA_PREFIX}/lib/pkgconfig/carla-host-plugin.pc" ]]; then
  echo "Carla prefix not found; building Carla first..."
  "${SCRIPT_DIR}/build-carla.sh"
fi

export PKG_CONFIG_PATH="${CARLA_PREFIX}/lib/pkgconfig:${PKG_CONFIG_PATH:-}"

BASELINE_FLAGS="-O2 -march=x86-64 -mtune=generic -mno-avx -mno-avx2 -mno-fma"
export CFLAGS="${BASELINE_FLAGS}"
export CXXFLAGS="${BASELINE_FLAGS}"

cd "${APP_DIR}"

if [[ ! -d "${BUILD_DIR}" ]]; then
  meson setup "${BUILD_DIR}" \
    --prefix="${STAGE_DIR}" \
    --buildtype=plain \
    -Dprogram_name=Katnista \
    -Dappimage=true \
    -Dcarla=enabled \
    -Dcarla_binaries_dir="${CARLA_PREFIX}/lib/carla" \
    -Dcheck_updates=false \
    -Dmanpage=false \
    -Dcompletions=false \
    -Duser_manual=false \
    -Dnative_build=false \
    -Dextra_optimizations=false \
    -Dextra_extra_optimizations=false \
    -Dtests=false \
    -Dbundled_plugins=false \
    -Dwrap_mode=default
else
  meson configure "${BUILD_DIR}" \
    --prefix="${STAGE_DIR}" \
    -Dprogram_name=Katnista \
    -Dappimage=true \
    -Dcarla=enabled \
    -Dcarla_binaries_dir="${CARLA_PREFIX}/lib/carla" \
    -Dcheck_updates=false \
    -Dmanpage=false \
    -Dcompletions=false \
    -Duser_manual=false \
    -Dnative_build=false \
    -Dextra_optimizations=false \
    -Dextra_extra_optimizations=false \
    -Dtests=false \
    -Dbundled_plugins=false
fi

meson compile -C "${BUILD_DIR}" -j"$(nproc)"
rm -rf "${STAGE_DIR}"
meson install -C "${BUILD_DIR}" --no-rebuild

# Ensure Carla shared libraries are also present alongside staged binaries/bridges
STAGE_CARLA_DIR="${STAGE_DIR}/lib64/katnista/carla"
if [[ ! -d "${STAGE_DIR}/lib64" ]] && [[ -d "${STAGE_DIR}/lib" ]]; then
  STAGE_CARLA_DIR="${STAGE_DIR}/lib/katnista/carla"
fi
mkdir -p "${STAGE_CARLA_DIR}"
install -m 755 "${CARLA_PREFIX}"/lib/carla/libcarla_*.* "${STAGE_CARLA_DIR}/"

echo "=== Katnista Stage 1 build & staging complete: ${STAGE_DIR} ==="
