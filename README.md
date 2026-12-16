# Katnista — Stage 0 Clean Baseline Build (Linux x86-64)

Katnista is a Linux-only x86-64 Digital Audio Workstation derived from **Zrythm v1.0.0** and **Carla (>= 2.6.0)**, built strictly for baseline x86-64 CPUs (no AVX / AVX2 / AVX-512 / FMA) and Intel/AMD Mesa GPUs.

## Platform & Hardware Guarantees
- **OS & Architecture:** Linux `x86_64` only (non-Linux targets fail configuration cleanly).
- **CPU Baseline:** `-march=x86-64 -mtune=generic -mno-avx -mno-avx2 -mno-fma` enforced globally across Carla, Katnista, and all Meson/CMake subprojects (`native_build=false`, `extra_optimizations=false`, `extra_extra_optimizations=false`, zero `-ffast-math`).
- **Graphics Default:** Defaults to `GSK_RENDERER=cairo` in `main()` unless overridden by the user, preventing Wayland/X11 Vulkan/GL crashes on Intel and AMD GPUs. Zero NVIDIA/CUDA dependencies.
- **Audio & Plugins:** `USE_WEAK_JACK=1` (`-Dappimage=true`) for distro-agnostic PipeWire-JACK / JACK runtime loading, plus local headless/bridge-only Carla `>= 2.6.0` (`carla-host-plugin`, `carla-discovery-native`, `carla-bridge-native`, `carla-bridge-lv2-x11`).
- **Privacy & Licensing:** Online telemetry and update phone-home are disabled. Preserves GNU AGPL-3.0-or-later (`COPYING`, `LICENSES/LicenseRef-ZrythmLicense.txt`); see `THIRD_PARTY_NOTICES.md`.

---

## Fedora 45 Dependencies (`dnf`)

```bash
sudo dnf install -y \
  git meson ninja-build gcc gcc-c++ make cmake gettext pkgconf flex bison \
  guile30 libxml2 xdg-utils xorg-x11-server-Xvfb \
  gtk4-devel libadwaita-devel libpanel-devel glib2-devel gtksourceview5-devel \
  graphene-devel libepoxy-devel fontconfig-devel pango-devel libX11-devel \
  alsa-lib-devel pulseaudio-libs-devel pipewire-jack-audio-connection-kit-devel \
  fftw-devel libsndfile-devel libsamplerate-devel soxr-devel rubberband-devel \
  libchromaprint-devel vamp-plugin-sdk-devel \
  lilv-devel lv2-devel serd-devel sord-devel sratom-devel zix-devel \
  libcyaml-devel libyaml-devel yyjson-devel libzstd-devel xxhash-devel \
  pcre2-devel libcurl-devel dbus-devel fluidsynth-devel liblo-devel
```

---

## Reproducible Build Commands

### 1. Build Local Carla (>= 2.6.0)
```bash
./scripts/build-carla.sh
```
Installs headless/bridge-only Carla into `deps/carla-prefix`.

### 2. Configure, Compile, and Stage Katnista
```bash
./scripts/build-katnista.sh
```
Builds Katnista into `build/` and stages the complete installation into `stage/`.

### 3. Run Katnista
```bash
./stage/bin/katnista --version
./stage/bin/katnista --dummy
```
To capture a headless startup screenshot under Xvfb:
```bash
xvfb-run -a -s "-screen 0 1280x800x24" \
  ./stage/bin/katnista --dummy --screenshot ./shots/startup.png
```
