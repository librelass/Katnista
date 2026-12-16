<div align="center">

<img src="data/icon-themes/katnista-dark/scalable/apps/org.katnista.Katnista.svg" alt="Katnista logo" width="160"/>

# Katnista

**A free, open-source digital audio workstation for Intel/AMD (x86-64) Linux**

Built for streamlined editing workflows, flexible automation, mixing,
chord assistance, and native Linux audio plugin hosting.

[![Version](https://img.shields.io/badge/version-1.0.0-blue)](CHANGELOG.md)
[![Platform](https://img.shields.io/badge/platform-Linux%20x86--64%20%28Intel%2FAMD%29-lightgrey)](#-requirements)
[![License](https://img.shields.io/badge/license-AGPL--3.0--or--later-green)](COPYING)
[![Built with](https://img.shields.io/badge/built%20with-GTK4%20·%20Meson-orange)](BUILD_FROM_SOURCE.md)

</div>

---

![Katnista main window with the Vocal Tune editor open](shots/stage34_fullclip_1366.png) ![Katnista on the first launch](shots/stage2_workspace.png)

Katnista is a digital audio workstation for Intel/AMD (x86-64) Linux,
derived from [Zrythm](https://www.zrythm.org/) v1.0.0
(AGPL-3.0-or-later) and [Carla](https://kx.studio/Applications:Carla).
It offers a built-in monophonic vocal pitch-correction and editing
studio with Melodyne-style pitch-curve editing, inspired by the Vocal
Tune feature of Audio Evolution Mobile Studio (workflow reference only),
and a keyboard-friendly interface built on GTK4 / libadwaita.
Katnista is an independent derivative fork: see the
[trademark and affiliation notice](#-trademarks-and-affiliation) below.

## Highlights

- **Built-in Vocal Tune Studio**: a full pitch-correction and
  pitch-editing environment for vocals, inspired by Audio Evolution
  Mobile's Vocal Tune Studio
- **Streamlined arranging**: a focused timeline with chords, scales and
  markers tracks, adaptive linking, and quick clip editing
- **Flexible automation**: draw and edit automation across any parameter
- **Chord assistance**: chord track and scale assistance built into the
  arrangement workflow
- **Native plugin hosting**: LV2 support natively, with VST2, VST3,
  LADSPA and more hosted through the bundled Carla runtime, with insert
  slots, sends and a full mixer/fader workflow
- **Clean UI**: GTK4 + libadwaita with a Catppuccin Mocha (blue) dark
  theme and HiDPI support

---

Katnista ships with a **built-in Vocal Tune** — a dedicated,
monophonic pitch-correction and pitch-editing environment for vocal
recordings/audio. Its workflow is inspired by the Vocal Tune Studio feature of
[Audio Evolution Mobile](https://www.extreamsd.com/) by eXtream
Software Development and by
Melodyne-style editors; this is a workflow reference only — Katnista is
an independent implementation and is not affiliated with, sponsored by,
or endorsed by the makers of either product. Open it directly on any
audio clip, edit inline or in a pop-out window, and shape every aspect
of the performance:

| | |
| --- | --- |
| ![Vocal Tune Studio embedded in the main window](shots/stage3_vocal_tune_embedded.png) | ![Vocal Tune Studio, pop-out window](shots/stage3_vocal_tune_popout.png) |
| *Embedded in the clip editor* | *Pop-out window* |

- **Pitch editor**: visualize and redraw the detected pitch over
  the waveform on a piano-roll style grid, with wave, **Pitch & Time**
  and **Time Only** views
- **Analysis & key detection**: automatic pitch analysis with
  **Detect Key**, chromatic or **Snap: Scale** snapping, and per-region
  or full-file processing
- **Correction**: note sensitivity, retune time, retune amount and
  pitch quantize, from subtle natural correction to hard auto-tune
- **Tone shaping**: volume, formant correction and formant shift in
  semitones
- **Vibrato**: depth, rate, pre-delay and rate-delay controls for
  natural or stylized vibrato
- **Algorithms & tools**: **PSOLA** and **R3 Finer** modes, sibilance
  protection, plus select, split and erase editing tools

## Requirements

| Component | Requirement |
| --- | --- |
| OS | Linux, Intel/AMD x86-64 only (no ARM, 32-bit, macOS or Windows) |
| Toolkit | GTK4, libadwaita, libpanel |
| Audio/MIDI | ALSA, PulseAudio, JACK / PipeWire-JACK (loaded dynamically); SDL2 / RtAudio / RtMidi optional (disabled by default) |
| Plugins | Carla: a hard build dependency of the bundled build (`-Dcarla=enabled`) |

Katnista builds for strict baseline x86-64 — no AVX, AVX2, AVX-512, FMA
or `-ffast-math` — so it runs on any Intel or AMD 64-bit CPU, however
old. ARM and other architectures are not supported.

## Building from source

Katnista uses the **Meson** build system. The full, verified
step-by-step guide (including the complete Fedora dependency list and
building Carla from source) lives in [BUILD_FROM_SOURCE.md](BUILD_FROM_SOURCE.md).

Quick start (see [BUILD_FROM_SOURCE.md](BUILD_FROM_SOURCE.md) for the
complete, verified Fedora dependency list — the list there is
exhaustive and the partial lists below are not sufficient on their own):

```bash
# 1. Install the full dependency set from BUILD_FROM_SOURCE.md, then:
# 2. Build Carla (repo-provided script) and Katnista
./scripts/build-carla.sh
./scripts/build-katnista.sh

# 3. Run
./stage/bin/katnista_launch
```

The bundled scripts build a pinned Carla into `deps/carla-prefix` and
stage the result under `stage/` with strict baseline x86-64 flags.
With a suitable system Carla already built and installed (the distro
`Carla-devel` package is **not** sufficient — see the notes in
[BUILD_FROM_SOURCE.md](BUILD_FROM_SOURCE.md)), a direct Meson build
also works; `program_name` already defaults to `Katnista`:

```bash
meson setup builddir --buildtype=release
meson compile -C builddir
meson install -C builddir
```

> **Note:** if `meson setup` complains about a meson version mismatch
> (e.g. `2.6.0`), see the troubleshooting section in
> [BUILD_FROM_SOURCE.md](BUILD_FROM_SOURCE.md).

## Contributing

Contributions are welcome! Please read
[CONTRIBUTING.md](CONTRIBUTING.md) and the
[CONTRIBUTOR_CERTIFICATE_OF_ORIGIN](CONTRIBUTOR_CERTIFICATE_OF_ORIGIN)
before opening a pull request. Development internals are documented in
the [doc/dev](doc/dev) directory.

## Contributors

- [librelass](https://github.com/librelass) — owner and maintainer

## Acknowledgments

Katnista stands on the shoulders of great free-software projects:

- [Zrythm](https://www.zrythm.org/) by Alexandros Theodotou and
  contributors: the DAW Katnista is derived from. [AUTHORS](AUTHORS),
  [THANKS](THANKS) and [TRANSLATORS](TRANSLATORS) document the upstream
  Zrythm contributors and are preserved with this repository.
- The GTK / libadwaita teams and the wider GNU/Linux audio community

Every bundled third-party component and its license:

| Project | Role | License |
| --- | --- | --- |
| [Zrythm](https://www.zrythm.org/) v1.0.0 | Upstream DAW Katnista is derived from | AGPL-3.0-or-later (with Section 7 trademark terms) |
| [Carla](https://kx.studio/Applications:Carla) | Plugin host runtime (pinned build) | GPL-2.0-or-later |
| GTK 4 / GLib / Cairo / Pango | GUI toolkit and platform libraries | LGPL-2.1-or-later (Cairo also MPL-1.1) |
| libadwaita / libpanel / GtkSourceView 5 | Modern GTK UI widgets | LGPL-2.1-or-later |
| [Catppuccin](https://github.com/catppuccin/catppuccin) Mocha palette | Color scheme of the bundled theme | MIT |
| Google Sans Flex | Bundled UI typeface | SIL Open Font License 1.1 |
| DSEG14 Classic MINI | Bundled 7-segment display font | SIL Open Font License 1.1 |
| kissfft | FFT library (`ext/`) | BSD-3-Clause |
| midilib | MIDI library (`ext/`) | MIT |
| weakjack | Dynamic JACK/PipeWire-JACK loading (`ext/`) | GPL-2.0-or-later |
| whereami | Executable-path helper (`ext/`) | MIT / WTFPL |
| zita-resampler | Resampler (`ext/`) | GPL-3.0-or-later |
| vamp-plugins | Vamp analysis plugins (`ext/`) | BSD / MIT / GPL |

Full attributions, copyright lines, pinned versions and the licenses of
the dynamically linked system libraries (FFTW3, Rubber Band, libsndfile,
libsamplerate, libsoxr, Chromaprint, LV2/lilv, ALSA, PulseAudio and
more) are documented in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Trademarks and affiliation

Katnista is an **independent derivative fork** of Zrythm v1.0.0. It is
**not affiliated with, sponsored by, or endorsed by** the Zrythm
project, its author, the makers of Carla, Celemony (Melodyne), eXtream
Software Development (Audio Evolution Mobile), or any other third-party
project or brand mentioned in this README. All product names, logos and brands are
property of their respective owners and are used here only for
identification and truthful reference (nominative fair use).

"Zrythm" and the Zrythm logo are trademarks of Alexandros Theodotou; the upstream trademark policy this
repository inherits is in [TRADEMARKS.md](TRADEMARKS.md).

## License

Katnista is free software licensed under the
**GNU Affero General Public License v3.0 or later** (AGPL-3.0-or-later,
with the additional Section 7 trademark terms documented in
`LicenseRef-ZrythmLicense.txt`), inherited from Zrythm. Katnista-specific
changes are © 2026 LibreLass; all upstream Zrythm and Carla copyright
notices are preserved. See [COPYING](COPYING),
[LICENSES/LicenseRef-ZrythmLicense.txt](LICENSES/LicenseRef-ZrythmLicense.txt)
and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for details.
