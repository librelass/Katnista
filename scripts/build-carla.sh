#!/usr/bin/env bash
# Reproducible local headless/bridge-only Carla (>= 2.6.0) build for Katnista
# Targets strict baseline Linux x86-64 (no AVX, AVX2, AVX-512, FMA, or -ffast-math).

set -euo pipefail

if [[ "$(uname -s)" != "Linux" ]] || [[ "$(uname -m)" != "x86_64" ]]; then
  echo "ERROR: Katnista Carla build supports Linux x86_64 only." >&2
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
CARLA_SRC="${APP_DIR}/deps/carla-src"
CARLA_PREFIX="${APP_DIR}/deps/carla-prefix"
CARLA_COMMIT="97a9e0740baf6df2df942495c02532a624c44682"

if [[ ! -f "${CARLA_SRC}/Makefile" ]]; then
  mkdir -p "${APP_DIR}/deps"
  git clone --depth 1 --branch main https://github.com/falkTX/Carla.git "${CARLA_SRC}"
fi

# Ensure spaces in workspace path never break GNU Make rules using $(CURDIR)
sed -i 's|^MODULEDIR := \$(CURDIR)/build/modules/Debug$|MODULEDIR := build/modules/Debug|' "${CARLA_SRC}/Makefile"
sed -i 's|^MODULEDIR := \$(CURDIR)/build/modules/Release$|MODULEDIR := build/modules/Release|' "${CARLA_SRC}/Makefile"

# Ensure NOOPT never injects -ffast-math
sed -i 's|^BASE_OPTS  = -O2 -ffast-math -fdata-sections -ffunction-sections -DBUILDING_CARLA_NOOPT$|BASE_OPTS  = -O2 -fdata-sections -ffunction-sections -DBUILDING_CARLA_NOOPT|' "${CARLA_SRC}/source/Makefile.mk"

# Ensure all Carla shared libraries embed proper DT_SONAME (relocatable linking)
python3 - "${CARLA_SRC}" <<'PYEOF'
import pathlib, sys
src = pathlib.Path(sys.argv[1])
patches = [
    (
        src / "source/backend/Makefile",
        "$(STANDALONE_SHARED) -o $@",
        "$(STANDALONE_SHARED) -Wl,-soname,$(notdir $@) -o $@",
    ),
    (
        src / "source/backend/utils/Makefile",
        "$(SHARED) -o $@",
        "$(SHARED) -Wl,-soname,$(notdir $@) -o $@",
    ),
    (
        src / "source/plugin/Makefile",
        "$(SHARED) $(NATIVE_LINK_FLAGS) -o $@",
        "$(SHARED) -Wl,-soname,$(notdir $@) $(NATIVE_LINK_FLAGS) -o $@",
    ),
    (
        src / "source/plugin/Makefile",
        "$(SHARED) $(SYMBOLS_NATIVE) $(NATIVE_LINK_FLAGS) -o $@",
        "$(SHARED) -Wl,-soname,$(notdir $@) $(SYMBOLS_NATIVE) $(NATIVE_LINK_FLAGS) -o $@",
    ),
    # Fix upstream Carla water::Array::removeRange use-after-free when resolving
    # ".." in $ORIGIN/../lib64/... relocatable library paths: destroy e[0..n-1]
    # BEFORE memmove instead of destroying duplicate live elements at the tail.
    (
        src / "source/modules/water/containers/Array.h",
        "            ElementType* const e = data.elements + startIndex;\n\n"
        "            const int numToShift = numUsed - endIndex;\n"
        "            if (numToShift > 0)\n"
        "                data.moveMemory (e, e + numberToRemove, numToShift);\n\n"
        "            for (int i = 0; i < numberToRemove; ++i)\n"
        "                e[numToShift + i].~ElementType();",
        "            ElementType* const e = data.elements + startIndex;\n\n"
        "            for (int i = 0; i < numberToRemove; ++i)\n"
        "                e[i].~ElementType();\n\n"
        "            const int numToShift = numUsed - endIndex;\n"
        "            if (numToShift > 0)\n"
        "                data.moveMemory (e, e + numberToRemove, numToShift);",
    ),
]
for path, old, new in patches:
    txt = path.read_text()
    if "-Wl,-soname,$(notdir $@)" not in txt or old in txt:
        txt = txt.replace(old, new)
        path.write_text(txt)
PYEOF

BASELINE_FLAGS="-O2 -march=x86-64 -mtune=generic -mno-avx -mno-avx2 -mno-fma"

MAKE_ARGS=(
  NOOPT=true
  LINUX=true
  HAVE_QT4=false
  HAVE_QT5=false
  HAVE_QT6=false
  HAVE_GTK2=false
  HAVE_GTK3=false
  HAVE_PYQT=false
  HAVE_FRONTEND=false
  HAVE_X11=true
  HAVE_ALSA=true
  HAVE_JACK=true
  HAVE_PULSEAUDIO=true
  HAVE_FLUIDSYNTH=false
  HAVE_HYLIA=false
  CFLAGS="${BASELINE_FLAGS}"
  CXXFLAGS="${BASELINE_FLAGS}"
)

CARLA_REV="vendored"
if [[ -d "${CARLA_SRC}/.git" ]]; then
  CARLA_REV="$(git -C "${CARLA_SRC}" rev-parse --short HEAD)"
fi
echo "=== Building Carla (${CARLA_REV}) ==="
make -C "${CARLA_SRC}" -j"$(nproc)" "${MAKE_ARGS[@]}" \
  backend bridges-plugin bridges-ui discovery plugin

echo "=== Installing Carla into ${CARLA_PREFIX} ==="
rm -rf "${CARLA_PREFIX}"
install -d \
  "${CARLA_PREFIX}/bin" \
  "${CARLA_PREFIX}/lib/carla" \
  "${CARLA_PREFIX}/lib/pkgconfig" \
  "${CARLA_PREFIX}/include/carla/includes" \
  "${CARLA_PREFIX}/include/carla/utils"

# Libraries and binaries
install -m 755 "${CARLA_SRC}"/bin/libcarla_*.* "${CARLA_PREFIX}/lib/carla/"
install -m 755 "${CARLA_SRC}"/bin/*bridge-* "${CARLA_SRC}"/bin/carla-discovery-* "${CARLA_PREFIX}/lib/carla/"
install -m 755 "${CARLA_SRC}/data/carla-single" "${CARLA_PREFIX}/bin/"
sed -i "s?X-PREFIX-X?${CARLA_PREFIX}?g" "${CARLA_PREFIX}/bin/carla-single"

# Headers
install -m 644 \
  "${CARLA_SRC}/source/backend/CarlaBackend.h" \
  "${CARLA_SRC}/source/backend/CarlaHost.h" \
  "${CARLA_SRC}/source/backend/CarlaUtils.h" \
  "${CARLA_SRC}/source/backend/CarlaEngine.hpp" \
  "${CARLA_SRC}/source/backend/CarlaPlugin.hpp" \
  "${CARLA_PREFIX}/include/carla/"

install -m 644 \
  "${CARLA_SRC}/source/includes/CarlaDefines.h" \
  "${CARLA_SRC}/source/includes/CarlaMIDI.h" \
  "${CARLA_SRC}/source/includes/CarlaNative.h" \
  "${CARLA_SRC}/source/includes/CarlaNativePlugin.h" \
  "${CARLA_PREFIX}/include/carla/includes/"

install -m 644 \
  "${CARLA_SRC}/source/utils/CarlaUtils.hpp" \
  "${CARLA_PREFIX}/include/carla/utils/"

# pkg-config files (escape spaces cleanly for pkg-config/Meson compatibility)
CARLA_VERSION="$(grep -E '^VERSION\s*:=' "${CARLA_SRC}/Makefile" | awk -F':=' '{print $2}' | xargs)"
python3 - "${CARLA_SRC}" "${CARLA_PREFIX}" "${CARLA_VERSION}" <<'PYEOF'
import pathlib, sys
carla_src = pathlib.Path(sys.argv[1])
carla_prefix = sys.argv[2]
version = sys.argv[3]
pc_prefix = carla_prefix.replace(" ", "\\ ")
pc_libdir = pc_prefix + "/lib"
pc_includedir = pc_prefix + "/include"
for pc in ["carla-host-plugin.pc", "carla-native-plugin.pc", "carla-standalone.pc", "carla-utils.pc"]:
    txt = (carla_src / "data" / "pkgconfig" / pc).read_text()
    # Strip hardcoded -Wl,-rpath,${carla_libdir} so binaries stay 100% relocatable
    txt = txt.replace("-Wl,-rpath,${carla_libdir} ", "")
    txt = txt.replace("-Wl,-rpath,${libdir}/carla ", "")
    txt = txt.replace("X-PREFIX-X", pc_prefix)
    txt = txt.replace("X-LIBDIR-X", pc_libdir)
    txt = txt.replace("X-INCLUDEDIR-X", pc_includedir)
    txt = txt.replace("X-VERSION-X", version)
    (pathlib.Path(carla_prefix) / "lib" / "pkgconfig" / pc).write_text(txt)
PYEOF

echo "=== Carla installed cleanly (Version: ${CARLA_VERSION}) ==="
ls -la "${CARLA_PREFIX}/lib/carla" "${CARLA_PREFIX}/lib/pkgconfig"
