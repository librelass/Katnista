# SPDX-FileCopyrightText: © 2026 LibreLass
# SPDX-License-Identifier: AGPL-3.0-or-later

vocal_tune_srcs = files([
  'analyzer.cpp',
  'pitch_curve.cpp',
  'time_map.cpp',
  'synthesizer.cpp',
  'persistence.cpp',
  'state.cpp',
])

katnista_vocal_tune_lib = static_library (
  'katnista_vocal_tune',
  sources: vocal_tune_srcs,
  dependencies: [
    dependency ('glib-2.0'),
    dependency ('rubberband'),
    dependency ('threads'),
    fftw3_deps,
    yyjson_dep,
    libm,
  ],
  include_directories: all_inc,
  cpp_args: [
    '-std=gnu++20',
    '-march=x86-64',
    '-mtune=generic',
    '-mno-avx',
    '-mno-avx2',
    '-mno-fma',
    '-O2',
    '-Wall',
    '-Wextra',
    '-Wno-unused-parameter',
  ],
  pic: true,
)
