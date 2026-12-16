# Third-Party Notices & Attributions

**Katnista** (Copyright © 2026 **LibreLass**) is derived from **Zrythm v1.0.0** and integrates **Carla** (`falkTX/Carla`).
Katnista preserves GNU AGPL-3.0-or-later (`COPYING` and `LICENSES/LicenseRef-ZrythmLicense.txt`) and all upstream Zrythm and Carla copyright notices.

---

## 1. Upstream Zrythm (v1.0.0)
- **Project:** Zrythm — Digital Audio Workstation
- **Upstream Source:** `https://gitlab.zrythm.org/zrythm/zrythm` (v1.0.0)
- **Copyright:** Copyright © 2018–2024 Alexandros Theodotou `<alex@zrythm.org>` and the Zrythm contributors (see `AUTHORS`, `THANKS`, and `TRANSLATORS`)
- **License:** GNU Affero General Public License v3.0 or later (`AGPL-3.0-or-later`) with Section 7 trademark terms (`LICENSES/LicenseRef-ZrythmLicense.txt`)
- **Trademark Notice:** "Zrythm" and the Zrythm logo are trademarks of Alexandros Theodotou. Katnista is an independent derivative work and uses the Katnista name (`-Dprogram_name=Katnista`).

---

## 2. Carla Plugin Host (`falkTX/Carla`, >= 2.6.0)
- **Project:** Carla Audio Plugin Host
- **Upstream Repository:** `https://github.com/falkTX/Carla.git`
- **Branch:** `main`
- **Pinned Commit SHA:** `97a9e0740baf6df2df942495c02532a624c44682` (2026-03-19)
- **Version:** `2.6.0-alpha1`
- **Copyright:** Copyright © 2011–2026 Filipe Coelho `<falktx@falktx.com>` and contributors
- **License:** GNU General Public License v2.0 or later (`GPL-2.0-or-later`), with bundled third-party modules under their respective compatible open-source licenses (see `deps/carla-src/doc/GPL.txt` and `deps/carla-src/source/modules/`)

---

## 3. Bundled Third-Party Components in `ext/`
All upstream copyright headers and SPDX license identifiers inside `ext/` are preserved verbatim, including:
- **kissfft** — BSD-3-Clause (Mark Borgerding)
- **midilib** — MIT / permissive (see `ext/midilib/`)
- **weakjack** — GPL-2.0-or-later (Robin Gareus) — used for runtime dynamic `libjack` / PipeWire-JACK loading (`USE_WEAK_JACK=1`)
- **whereami** — MIT / WTFPL (Gregory Pakosz)
- **zita-resampler** — GPL-3.0-or-later (Fons Adriaensen)
- **vamp-plugins** — BSD / MIT / GPL (see `ext/vamp-plugins/`)
- **DSEG14 Font** (`data/fonts/DSEG14-Classic-MINI`) — SIL Open Font License 1.1 (keshikan)

---

## 4. Bundled Typography & Color Palette
- **Google Sans Flex** (`data/fonts/GoogleSansFlex/GoogleSansFlex-Regular.ttf`, `GoogleSansFlex-Bold.ttf`)
  - **Upstream Repository:** `https://github.com/googlefonts/googlesans-flex`
  - **Pinned Commit SHA:** `5d9c9bc687190eefd49a8b0c268ef881be0843f7`
  - **Instances:** Static TrueType instances (`Regular 400` and `Bold 700`, pinned at `opsz=14, wdth=100, ROND=0, slnt=0, GRAD=0`, zero variable tables)
  - **License:** SIL Open Font License 1.1 (`data/fonts/GoogleSansFlex/OFL-GoogleSansFlex.txt`, no Reserved Font Names)
- **Catppuccin Mocha Palette** (`data/css-themes/katnista-mocha-blue.css`, `inc/utils/ui.h`)
  - **Project:** Catppuccin (`https://github.com/catppuccin/catppuccin`)
  - **License:** MIT License

---

## 5. System Libraries & Build Dependencies (Linux x86-64)
Katnista links dynamically against standard Linux open-source libraries (zero NVIDIA/CUDA dependencies):
- **GTK 4** (`LGPL-2.1-or-later`), **GLib / GIO / GObject** (`LGPL-2.1-or-later`), **Cairo** (`LGPL-2.1-or-later / MPL-1.1`), **Pango** (`LGPL-2.1-or-later`), **Graphene** (`MIT`), **libepoxy** (`MIT`)
- **libadwaita** (`LGPL-2.1-or-later`), **libpanel** (`LGPL-2.1-or-later`), **GtkSourceView 5** (`LGPL-2.1-or-later`)
- **FFTW3 / FFTW3f** (`GPL-2.0-or-later`), **libsndfile** (`LGPL-2.1-or-later`), **libsamplerate** (`BSD-2-Clause`), **libsoxr** (`LGPL-2.1-or-later`), **Rubber Band** (`GPL-2.0-or-later`), **Chromaprint** (`LGPL-2.1-or-later`)
- **LV2 / lilv / serd / sord / sratom / zix** (`ISC`), **Vamp Plugin SDK** (`MIT-style`)
- **ALSA (`libasound`)** (`LGPL-2.1-or-later`), **PulseAudio (`libpulse`)** (`LGPL-2.1-or-later`), **JACK / PipeWire-JACK** (loaded dynamically via `weakjack`)
- **libcyaml** (`ISC`), **libyaml** (`MIT`), **yyjson** (`MIT`), **libzstd** (`BSD-3-Clause`), **xxHash** (`BSD-2-Clause`), **PCRE2** (`BSD-3-Clause`), **libcurl** (`MIT/curl`), **libbacktrace** (`BSD-3-Clause`)
