#!/usr/bin/env bash
# Build a Katnista .AppImage from the staged install tree (stage/).
# Linux x86-64 only.
#
# Usage:
#   ./scripts/make-appimage.sh            # uses existing stage/
#   ./scripts/make-appimage.sh --rebuild  # run scripts/build-katnista.sh first
#
# Requires: stage/ populated by scripts/build-katnista.sh, plus
# linuxdeploy and appimagetool (downloaded automatically into
# ~/appimage-tools if missing).

set -euo pipefail

if [[ "$(uname -s)" != "Linux" ]] || [[ "$(uname -m)" != "x86_64" ]]; then
  echo "ERROR: Katnista AppImage packaging supports Linux x86_64 only." >&2
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
STAGE_DIR="${APP_DIR}/stage"
VERSION="$(tr -d '[:space:]' < "${APP_DIR}/VERSION.txt")"
OUT_NAME="Katnista-${VERSION}-x86_64.AppImage"
BUILD_DIR="${APP_DIR}/build/appimage"
APPDIR="${BUILD_DIR}/AppDir"
TOOLS_DIR="${HOME}/appimage-tools"

if [[ "${1:-}" == "--rebuild" ]]; then
  "${SCRIPT_DIR}/build-katnista.sh"
fi

if [[ ! -x "${STAGE_DIR}/bin/katnista" ]]; then
  echo "No staged build found; running scripts/build-katnista.sh..."
  "${SCRIPT_DIR}/build-katnista.sh"
fi

# ---------------------------------------------------------------------------
# Fetch AppImage tooling if needed
# ---------------------------------------------------------------------------
mkdir -p "${TOOLS_DIR}"
if [[ ! -x "${TOOLS_DIR}/linuxdeploy-x86_64.AppImage" ]]; then
  echo "Downloading linuxdeploy..."
  curl -sL -o "${TOOLS_DIR}/linuxdeploy-x86_64.AppImage" \
    "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage"
  chmod +x "${TOOLS_DIR}/linuxdeploy-x86_64.AppImage"
fi
if [[ ! -x "${TOOLS_DIR}/appimagetool-x86_64.AppImage" ]]; then
  echo "Downloading appimagetool..."
  curl -sL -o "${TOOLS_DIR}/appimagetool-x86_64.AppImage" \
    "https://github.com/AppImage/AppImageKit/releases/download/continuous/appimagetool-x86_64.AppImage"
  chmod +x "${TOOLS_DIR}/appimagetool-x86_64.AppImage"
fi

# ---------------------------------------------------------------------------
# Assemble the AppDir
# ---------------------------------------------------------------------------
echo "Assembling AppDir..."
rm -rf "${BUILD_DIR}"
mkdir -p "${APPDIR}"
cp -a "${STAGE_DIR}" "${APPDIR}/usr"
mkdir -p "${APPDIR}/usr/lib64"

# Bundle AGPL and third-party license texts inside the AppImage
mkdir -p "${APPDIR}/usr/share/licenses/katnista"
[[ -f "${APP_DIR}/COPYING" ]] && cp -a "${APP_DIR}/COPYING" "${APPDIR}/usr/share/licenses/katnista/"
[[ -d "${APP_DIR}/LICENSES" ]] && cp -a "${APP_DIR}/LICENSES" "${APPDIR}/usr/share/licenses/katnista/"
[[ -f "${APP_DIR}/THIRD_PARTY_NOTICES.md" ]] && cp -a "${APP_DIR}/THIRD_PARTY_NOTICES.md" "${APPDIR}/usr/share/licenses/katnista/"

# GStreamer plugins (dlopened by libgstreamer; not pulled in by ldd)
GST_PLUG_DIR=""
for d in /usr/lib64/gstreamer-1.0 /usr/lib/x86_64-linux-gnu/gstreamer-1.0; do
  [[ -d "$d" ]] && GST_PLUG_DIR="$d" && break
done
if [[ -n "${GST_PLUG_DIR}" ]]; then
  cp -a "${GST_PLUG_DIR}" "${APPDIR}/usr/lib64/gstreamer-1.0"
else
  echo "WARNING: gstreamer-1.0 plugin dir not found; GStreamer playback may not work." >&2
fi

# GIO modules (dconf settings backend etc.)
for d in /usr/lib64/gio/modules /usr/lib/x86_64-linux-gnu/gio/modules; do
  if [[ -d "$d" ]]; then
    mkdir -p "${APPDIR}/usr/lib64/gio"
    cp -a "$d" "${APPDIR}/usr/lib64/gio/modules"
    break
  fi
done

# gdk-pixbuf loaders + a placeholder loaders.cache (@@APPDIR@@ is
# substituted at runtime by AppRun, since the AppImage mounts at a
# random path)
PIXBUF_BASE=""
for d in /usr/lib64/gdk-pixbuf-2.0 /usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0; do
  [[ -d "$d" ]] && PIXBUF_BASE="$d" && break
done
if [[ -n "${PIXBUF_BASE}" ]]; then
  cp -a "${PIXBUF_BASE}" "${APPDIR}/usr/lib64/gdk-pixbuf-2.0"
  find "${APPDIR}/usr/lib64/gdk-pixbuf-2.0" -name "loaders.cache" -delete
  if [[ -f "${PIXBUF_BASE}/2.10.0/loaders.cache" ]]; then
    sed "s|${PIXBUF_BASE}|@@APPDIR@@/usr/lib64/gdk-pixbuf-2.0|g" \
      "${PIXBUF_BASE}/2.10.0/loaders.cache" \
      > "${APPDIR}/usr/lib64/gdk-pixbuf-2.0/2.10.0/loaders.cache"
  fi
fi

# Desktop file: fix the hardcoded build-machine Exec path
sed -i -E 's|^Exec=.*|Exec=katnista_launch|' \
  "${APPDIR}/usr/share/applications/org.katnista.Katnista.desktop"
cp "${APPDIR}/usr/share/applications/org.katnista.Katnista.desktop" \
  "${APPDIR}/org.katnista.Katnista.desktop"

# Icon (hicolor SVG) at AppDir root for linuxdeploy/appimagetool
cp "${APPDIR}/usr/share/icons/hicolor/scalable/apps/org.katnista.Katnista.svg" \
  "${APPDIR}/org.katnista.Katnista.svg"

# ---------------------------------------------------------------------------
# AppRun: relocate runtime environment to the mounted AppImage
# ---------------------------------------------------------------------------
cat > "${APPDIR}/AppRun" << 'EOF'
#!/bin/bash
# Katnista AppImage runtime environment
set -e

APPDIR="${APPDIR:-$(cd "$(dirname "$(readlink -f "$0")")" && pwd)}"
export APPDIR

USR="${APPDIR}/usr"

export LD_LIBRARY_PATH="${USR}/lib64/katnista/carla:${USR}/lib64/katnista:${USR}/lib/x86_64-linux-gnu/katnista/carla:${USR}/lib/x86_64-linux-gnu/katnista:${USR}/lib64:${USR}/lib/x86_64-linux-gnu:${USR}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
export GSETTINGS_SCHEMA_DIR="${USR}/share/glib-2.0/schemas"
export GSETTINGS_BACKEND=dconf
export GIO_MODULE_DIR="${USR}/lib64/gio/modules"
export GST_PLUGIN_SYSTEM_PATH_1_0="${USR}/lib64/gstreamer-1.0"

# gdk-pixbuf loaders.cache with mount-point-independent paths
if [ -f "${USR}/lib64/gdk-pixbuf-2.0/2.10.0/loaders.cache" ]; then
  CACHE_DIR="${XDG_CACHE_HOME:-${HOME}/.cache}/katnista-appimage"
  mkdir -p "${CACHE_DIR}"
  sed "s|@@APPDIR@@|${APPDIR}|g" \
    "${USR}/lib64/gdk-pixbuf-2.0/2.10.0/loaders.cache" \
    > "${CACHE_DIR}/loaders.cache"
  export GDK_PIXBUF_MODULE_FILE="${CACHE_DIR}/loaders.cache"
fi

# let fontconfig/GTK see bundled fonts and icons in addition to system ones
export XDG_DATA_DIRS="${USR}/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"

exec "${USR}/bin/katnista" "$@"
EOF
chmod +x "${APPDIR}/AppRun"

# ---------------------------------------------------------------------------
# Deploy libraries with linuxdeploy
# ---------------------------------------------------------------------------
echo "Deploying shared libraries with linuxdeploy (this can take a minute)..."
export APPIMAGE_EXTRACT_AND_RUN=1
LDEP=()
LDEP+=(-e "${APPDIR}/usr/bin/katnista")
for so in "${APPDIR}"/usr/lib64/gstreamer-1.0/*.so \
          "${APPDIR}"/usr/lib64/gdk-pixbuf-2.0/*/loaders/*.so \
          "${APPDIR}"/usr/lib64/gio/modules/*.so; do
  [[ -e "$so" ]] && LDEP+=(-l "$so")
done

"${TOOLS_DIR}/linuxdeploy-x86_64.AppImage" \
  --appdir "${APPDIR}" \
  "${LDEP[@]}" \
  -d "${APPDIR}/org.katnista.Katnista.desktop" \
  -i "${APPDIR}/org.katnista.Katnista.svg" \
  > /dev/null

# linuxdeploy may rename/move things; make sure the desktop file and icon
# remain at the AppDir root where appimagetool expects them
[[ -f "${APPDIR}/org.katnista.Katnista.desktop" ]] || \
  cp "${APPDIR}/usr/share/applications/org.katnista.Katnista.desktop" \
     "${APPDIR}/org.katnista.Katnista.desktop"

# ---------------------------------------------------------------------------
# Produce the AppImage
# ---------------------------------------------------------------------------
cd "${BUILD_DIR}"
# --no-appstream: the inherited upstream metainfo contains placeholder
# URLs (katnista.local) that fail appstreamcli validation
"${TOOLS_DIR}/appimagetool-x86_64.AppImage" \
  --no-appstream \
  "${APPDIR}" "${APP_DIR}/${OUT_NAME}"

echo
echo "OK: ${APP_DIR}/${OUT_NAME}"
