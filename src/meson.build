# SPDX-FileCopyrightText: © 2019-2023 Alexandros Theodotou <alex@zrythm.org>
# SPDX-License-Identifier: LicenseRef-ZrythmLicense

zrythm_main = files ('main.c')
zrythm_srcs = files ([
  'project.c',
  'stage2_verify.c',
  'stage3_verify.c',
  'zrythm.c',
  'zrythm_app.c',
  ])

# add the translators C string header to the sources
if guile.found ()
  translators_c_h = configure_file (
    input: translators_c_header_gen_wrap,
    output: 'translators.h',
    command: [
      '@INPUT0@', '@OUTPUT@', 'about',
      meson_src_root / 'TRANSLATORS',
      ],
    )
  zrythm_srcs += translators_c_h
endif

subdir('actions')
subdir('dsp')
subdir('gui')
subdir('io')
subdir('plugins')
subdir('project')
subdir('schemas')
subdir('settings')
subdir('utils')

zrythm_link_libs = [
  widgets_lib,
  midilib,
  kissfft_lib,
  whereami_lib,
  zita_resampler_lib,
  optimized_audio_lib,
  optimized_utils_lib,
  vamp_plugins_lib,
  katnista_vocal_tune_lib,
  weakjack_lib,
  ]

# there are problems if added to zrythm_srcs directly
zrythm_lib_srcs = zrythm_srcs

# static is used in the executable and shared is
# used in tests
zrythm_lib = both_libraries (
  'zrythm-lib',
  sources: [
    zrythm_lib_srcs,
    ext_srcs,
    enum_files,
    ],
  dependencies: zrythm_deps,
  include_directories: all_inc,
  c_args: [ common_cflags, strict_cflags ],
  pic: true,
  link_with: zrythm_link_libs,
  )

objects = []

zrythm_exe = executable (
  prog_name_lowercase,
  sources: [
    zrythm_main,
    zrythm_resources,
    ],
  dependencies : [
    zrythm_deps,
    ],
  link_with: [
    zrythm_lib.get_static_lib (),
    ],
  export_dynamic: true,
  include_directories: all_inc,
  c_args: [ common_cflags ],
  link_args: common_ldflags,
  objects: objects,
  install: true,
  install_rpath: '$ORIGIN/../lib64/katnista/carla:$ORIGIN/../lib/katnista/carla:$ORIGIN/../lib64/zrythm/carla:$ORIGIN/../lib/zrythm/carla',
  )

# run stoat
if (stoat.found() and
  meson.get_compiler('c').get_id() == 'clang' and
  meson.get_compiler('cpp').get_id() == 'clang')
  run_target (
    'run_stoat',
    command: [ meson_src_root / 'scripts/run_stoat.sh', ],
    depends: [ zrythm_lib, ],
    )
endif
