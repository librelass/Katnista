# Zrythm v1 Build from Source - Reference Guide

> **Source**: Compilation log from a local Fedora machine (log kept in `shots/`)
> **Target**: Zrythm version 1.0.0 (v1 branch)  
> **System**: Fedora Linux (using DNF package manager)  
> **Build System**: Meson + Ninja

---

## Overview

This document records the successful process for compiling Zrythm v1 from source code. The build uses the **Meson** build system (not CMake, which was attempted but abandoned).

---

## Prerequisites

### Essential Tools
```bash
sudo dnf install -y git meson ninja-build gcc-c++ gettext pkgconf
```

### Build Utilities
```bash
sudo dnf install -y flex bison help2man doxygen python3-sphinx cppcheck clang-tools-extra sassc
```

---

## Required Dependencies

### Core Dependencies
All dependencies in a single installation command:

```bash
sudo dnf install -y \
  # Build & Development
  git meson ninja-build gcc-c++ gettext pkgconf flex bison help2man doxygen python3-sphinx \
  
  # GUI & GTK
  gtk4-devel libadwaita-devel libpanel-devel glib2-devel json-glib-devel \
  
  # Audio Backends
  alsa-lib-devel pulseaudio-libs-devel SDL2-devel rtaudio-devel rtmidi-devel \
  
  # Audio Processing
  fftw-devel rubberband-devel \
  libogg-devel libvorbis-devel flac-devel opus-devel \
  lame-devel mpg123-devel libchromaprint-devel soxr-devel \
  libsndfile-devel libsamplerate-devel \
  
  # LV2 & Plugin Support
  lilv-devel sord-devel serd-devel sratom-devel zix-devel \
  lv2-devel pcre2-devel xxhash-devel \
  
  # Configuration & Data
  libyaml-devel libcyaml-devel libzstd-devel graphviz-devel libgtop2-devel \
  
  # Scripting
  guile-devel guile22-devel \
  
  # Miscellaneous
  vamp-plugin-sdk-devel yyjson-devel boost-devel file-devel
```

### Carla Plugin Host (Must Build from Source)

The `Carla-devel` package from the repository is **insufficient**. You must build Carla from source:

```bash
cd ~
git clone https://github.com/falkTX/Carla.git
cd Carla
make PREFIX=/usr LIBDIR=/usr/lib64 -j$(nproc)
sudo make install PREFIX=/usr LIBDIR=/usr/lib64
cd ~/zrythm
```

> **Note**: After installing Carla from source, you can optionally remove the `Carla-devel` package if it was previously installed.

---

## Build Process

### 1. Clone the v1 Branch
```bash
cd ~/Documents/_Source_Code
git clone --branch v1 https://gitlab.com/zrythm/zrythm.git zrythm-1.0.0
cd zrythm-1.0.0
```

### 2. Configure the Build
```bash
meson setup builddir --buildtype=release
```

> **Note**: If you encounter a version mismatch error in `meson.build` regarding version `2.6.0`, you may need to temporarily edit the file:
> ```bash
> sed -i 's/2.6.0/2.5.10/g' meson.build
> ```
> After the build, restore the original version:
> ```bash
> git restore meson.build
> ```

### 3. Compile
```bash
meson compile -C builddir
```

> **Optional**: If you encounter static library issues, install:
> ```bash
> sudo dnf install -y libstdc++-static
> ```

### 4. Install
```bash
sudo meson install -C builddir
```

### 5. Run
```bash
zrythm
```

---

## Troubleshooting

### Issue: CMake Build Fails
- **Cause**: Zrythm v1 primarily uses Meson, not CMake.
- **Solution**: Switch to Meson build system as documented above.

### Issue: Missing Dependencies During Configuration
- **Symptom**: `meson setup` fails with "Dependency X not found"
- **Solution**: Install the missing `-devel` package. Refer to the comprehensive dependency list above.

### Issue: Carla Not Detected
- **Cause**: The `Carla-devel` package from the repository does not provide all necessary components.
- **Solution**: Build and install Carla from source as shown above.

### Issue: Version Mismatch in meson.build
- **Symptom**: Build fails due to version requirement mismatch.
- **Solution**: Temporarily adjust the version in `meson.build` (e.g., change `2.6.0` to `2.5.10`), then restore with `git restore meson.build` after successful configuration.

---

## Clean Build

To start fresh:
```bash
rm -rf builddir
meson setup builddir --buildtype=release
meson compile -C builddir
```

---

## Notes

- This build process was verified on a Fedora-based system using DNF.
- The v1 branch of Zrythm corresponds to version 1.0.0.
- The Meson build system is the recommended and working approach for this version.
- Ensure all `-devel` packages are installed for the respective libraries.

---

*Generated from the original compilation log (kept locally; sanitized copy in `shots/`)*
