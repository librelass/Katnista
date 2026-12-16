#!/usr/bin/env bash
# Automated Stage 3 Verification Gate for Katnista Vocal Tune
# Runs full Stage 2 regression gate (AVX/FMA=0, SONAME/$ORIGIN, WEAK_JACK,
# relocated ldd, real VST3 stress), Stage 3 DSP + Time Only + Workflow/Persistence
# benchmarks, and headless 1366x768 screenshot capture with hard pixel-dimension
# (<= 1366x768) and zero negative-GTK-slider-warning gates.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
STAGE_DIR="${APP_DIR}/stage"
RELOC_DIR="/tmp/katnista-stage3-reloc"

cleanup() {
  rm -rf "${RELOC_DIR}" /tmp/katnista_ws_shot_* /tmp/katnista_s3_* /tmp/katnista_stage3_export.wav /tmp/katnista_s3_presets.json
}
trap cleanup EXIT

cd "${APP_DIR}"

echo "=== [Stage 3 Gate 1] Full Stage 2 Hardware, Linking & Carla Regression Gate ==="
"${SCRIPT_DIR}/verify-stage2.sh"

echo "=== [Stage 3 Gate 2] Relocated Katnista Vocal Tune DSP, Time Only & Persistence Suite ==="
rm -rf "${RELOC_DIR}"
cp -a "${STAGE_DIR}" "${RELOC_DIR}"
"${RELOC_DIR}/bin/katnista" --verify-stage3

echo "=== [Stage 3 Gate 3] Headless 1366x768 UI Screenshots (4 Shots + Dimension & Zero-Warning Gates) ==="
mkdir -p "${APP_DIR}/shots"
SHOTS=(
  stage3_mainwindow_default.png
  stage3_vocal_tune_embedded.png
  stage3_vocal_tune_popout.png
  stage3_vocal_tune_time_only.png
  stage34_trimmed_1024.png
  stage34_fullclip_1366.png
)
for f in "${SHOTS[@]}"; do
  rm -f "${APP_DIR}/shots/${f}"
done

SHOT() {
  local w="$1" h="$2"
  shift 2
  timeout 300 env -i HOME="${HOME}" PATH="${PATH}" USER="${USER:-}" LANG="${LANG:-C.UTF-8}" \
    GDK_BACKEND=x11 KATNISTA_SHOT_W="${w}" KATNISTA_SHOT_H="${h}" GSK_RENDERER=cairo "$@" \
    xvfb-run -a -s "-screen 0 ${w}x${h}x24" \
    "${STAGE_DIR}/bin/katnista" --dummy --screenshot-vocal-tune "${APP_DIR}/shots" \
    >> "${APP_DIR}/shots/stage3_vocal_tune.log" 2>&1
}

: > "${APP_DIR}/shots/stage3_vocal_tune.log"
# Run 1: the four Stage 3 views at 1366x768 (steps 0-3).
SHOT 1366 768 KATNISTA_VT_MAX_STEP=3
# Run 2: Stage 3.4 trimmed 150 s vocal (clip_start=22.3 s, len=2.57 s), opens Full File at 1024x600.
SHOT 1024 600 KATNISTA_VT_ONLY_STEP=4
# Run 3: same trimmed vocal at 1366x768.
SHOT 1366 768 KATNISTA_VT_ONLY_STEP=5

python3 - "${APP_DIR}/shots" "${SHOTS[@]}" <<'PYEOF'
import os, struct, sys

shots_dir = sys.argv[1]
files = sys.argv[2:]
failed = False
for fn in files:
    p = os.path.join(shots_dir, fn)
    if not os.path.isfile(p) or os.path.getsize(p) < 24:
        print(f"ERROR: screenshot missing or empty: {p}", file=sys.stderr)
        failed = True
        continue
    with open(p, "rb") as f:
        hdr = f.read(24)
    if hdr[:8] != b"\x89PNG\r\n\x1a\n":
        print(f"ERROR: invalid PNG header: {p}", file=sys.stderr)
        failed = True
        continue
    w, h = struct.unpack(">II", hdr[16:24])
    size_kb = os.path.getsize(p) / 1024.0
    expected = {
        "stage34_trimmed_1024.png": (1024, 600),
        "stage34_fullclip_1366.png": (1366, 768),
    }.get(fn)
    ok = (w <= 1366 and h <= 768) and (expected is None or (w, h) == expected)
    status = "PASS" if ok else "FAIL"
    exp_note = f", expected {expected[0]}x{expected[1]}" if expected else ", limit <= 1366x768"
    print(f"  [{status}] {fn}: {w}x{h} ({size_kb:.1f} KiB{exp_note})")
    if not ok:
        print(f"ERROR: {fn} has wrong dimensions ({w}x{h})", file=sys.stderr)
        failed = True
if failed:
    sys.exit(1)
PYEOF

STAGE34_PASS_CNT="$(grep -c 'STAGE34_ASSERT_PASS' "${APP_DIR}/shots/stage3_vocal_tune.log" || true)"
STAGE34_FAIL_CNT="$(grep -c 'STAGE34_ASSERT_FAIL' "${APP_DIR}/shots/stage3_vocal_tune.log" || true)"
echo "  Stage 3.4 layout assertions: pass=${STAGE34_PASS_CNT} fail=${STAGE34_FAIL_CNT}"
grep 'STAGE34_ASSERT_' "${APP_DIR}/shots/stage3_vocal_tune.log" || true
if [[ "${STAGE34_FAIL_CNT}" -ne 0 || "${STAGE34_PASS_CNT}" -ne 2 ]]; then
  echo "ERROR: Stage 3.4 layout assertions failed (pass=${STAGE34_PASS_CNT}, expected 2; fail=${STAGE34_FAIL_CNT})" >&2
  exit 1
fi

NEG_WARN_CNT="$(grep -cE 'reported min .* -' "${APP_DIR}/shots/stage3_vocal_tune.log" || true)"
echo "  GTK negative min-size warning count: ${NEG_WARN_CNT}"
if [[ "${NEG_WARN_CNT}" -ne 0 ]]; then
  echo "ERROR: found ${NEG_WARN_CNT} negative GTK min-size warnings in stage3_vocal_tune.log:" >&2
  grep -E 'reported min .* -' "${APP_DIR}/shots/stage3_vocal_tune.log" | head -n 10 >&2
  exit 1
fi

echo "=== ALL STAGE 3 VERIFICATION GATES PASSED ==="
