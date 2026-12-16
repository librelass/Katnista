#!/usr/bin/env bash
# Automated Stage 2 Verification Gate for Katnista
# Runs hardware/portability audits, relocated Carla+VST3 stress tests,
# project lifecycle + undo/redo + offline WAV export tests, NaN/FTZ/DAZ checks,
# orphan bridge process checks, and headless UI regression screenshot capture.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
STAGE_DIR="${APP_DIR}/stage"
RELOC_DIR="/tmp/katnista-stage2-reloc"

cleanup() {
  rm -rf "${RELOC_DIR}" /tmp/katnista_ws_shot_* /tmp/katnista_s2_* /tmp/katnista_stage2_export.wav
}
trap cleanup EXIT

cd "${APP_DIR}"

echo "=== [Gate 1] Baseline x86-64 AVX/AVX2/AVX-512/FMA Audit ==="
BINARIES=(
  "${STAGE_DIR}/bin/katnista"
  "${STAGE_DIR}/lib64/katnista/carla/libcarla_host-plugin.so"
  "${STAGE_DIR}/lib64/katnista/carla/carla-discovery-native"
  "${STAGE_DIR}/lib64/katnista/carla/carla-bridge-native"
  "${STAGE_DIR}/lib64/katnista/carla/carla-bridge-lv2-gtk2"
  "${STAGE_DIR}/lib64/katnista/carla/carla-bridge-lv2-gtk3"
  "${STAGE_DIR}/lib64/katnista/carla/carla-bridge-lv2-x11"
)
for b in "${BINARIES[@]}"; do
  if [[ ! -f "${b}" ]]; then
    echo "ERROR: expected binary missing: ${b}" >&2
    exit 1
  fi
  cnt=$(( $(objdump -d "${b}" | grep -ciE '\b(vmov|vadd|vmul|vfmadd|vsub|vxor|ymm|zmm)' || true) ))
  echo "  $(basename "${b}"): AVX_FMA_COUNT=${cnt}"
  if [[ "${cnt}" -ne 0 ]]; then
    echo "ERROR: non-zero AVX/FMA count in ${b}" >&2
    exit 1
  fi
done

echo "=== [Gate 2] ELF SONAME / NEEDED / \$ORIGIN RUNPATH / WEAK_JACK Audit ==="
readelf -d "${STAGE_DIR}/lib64/katnista/carla/libcarla_host-plugin.so" | grep SONAME
readelf -d "${STAGE_DIR}/bin/katnista" | grep -E "NEEDED.*carla|RUNPATH|RPATH"
if readelf -d "${STAGE_DIR}/bin/katnista" | grep -qi "libjack"; then
  echo "ERROR: libjack hard-linked in katnista!" >&2
  exit 1
fi
echo "  libjack hard-link count: 0"

echo "=== [Gate 3] Relocated Prefix ldd + --version (${RELOC_DIR}) ==="
rm -rf "${RELOC_DIR}"
cp -a "${STAGE_DIR}" "${RELOC_DIR}"
LDD_OUT="$(ldd -r "${RELOC_DIR}/bin/katnista" 2>&1)"
NF_CNT="$(printf '%s\n' "${LDD_OUT}" | grep -c 'not found' || true)"
JACK_CNT="$(printf '%s\n' "${LDD_OUT}" | grep -ci 'libjack' || true)"
NV_CNT="$(printf '%s\n' "${LDD_OUT}" | grep -ciE 'nvidia|cuda' || true)"
echo "  ldd not_found=${NF_CNT} libjack=${JACK_CNT} nvidia_cuda=${NV_CNT}"
test "${NF_CNT}" -eq 0
test "${JACK_CNT}" -eq 0
test "${NV_CNT}" -eq 0
"${RELOC_DIR}/bin/katnista" --version | head -n 6

echo "=== [Gate 4] Relocated Real-VST3, Lifecycle, Export & Safety Suite ==="
"${RELOC_DIR}/bin/katnista" --verify-stage2

echo "=== [Gate 5] Orphan Carla Process Audit ==="
sleep 0.5
ORPHANS="$(pgrep -af 'carla-(bridge|discovery)' || true)"
if [[ -n "${ORPHANS}" ]]; then
  echo "ERROR: leftover Carla processes found:" >&2
  echo "${ORPHANS}" >&2
  exit 1
fi
echo "  leftover carla-bridge/carla-discovery processes: 0"

echo "=== [Gate 6] Headless UI Smoke Regression Screenshot ==="
mkdir -p "${APP_DIR}/shots"
timeout 120 env -i HOME="${HOME}" PATH="${PATH}" USER="${USER:-}" LANG="${LANG:-C.UTF-8}" \
  GDK_BACKEND=x11 KATNISTA_SHOT_W=1366 KATNISTA_SHOT_H=768 GSK_RENDERER=cairo \
  xvfb-run -a -s "-screen 0 1366x768x24" \
  "${STAGE_DIR}/bin/katnista" --dummy --screenshot-workspace "${APP_DIR}/shots/stage2_workspace.png" \
  > "${APP_DIR}/shots/stage2_workspace.log" 2>&1
ls -lh "${APP_DIR}/shots/stage2_workspace.png"

echo "=== ALL STAGE 2 VERIFICATION GATES PASSED ==="
