# SPDX-FileCopyrightText: © 2020 Alexandros Theodotou <alex@zrythm.org>
# SPDX-License-Identifier: LicenseRef-ZrythmLicense

theme_iconsdir = themesdir / 'icons'

# install Katnista dark icon theme
install_subdir (
  'katnista-dark',
  install_dir: theme_iconsdir)

install_icons = configure_file (
  output: 'install_tracktype_icons.sh',
  input: 'install_tracktype_icons.sh.in',
  configuration: {
    'BASH': bash.full_path (),
    'TRACK_TYPES_DIR': get_option ('datadir') / prog_name_lowercase / 'themes/icons/katnista-dark/scalable/tracktypes',
    'CMD1': os_windows ? 'cp' : 'ln',
    'CMD2': os_windows ? '-f' : '-s',
    'CMD3': os_windows ? '' : '-f',
    })

# create symlinks/copies for track icons
meson.add_install_script (
  meson.current_build_dir () / 'install_tracktype_icons.sh')

# install Katnista Catppuccin Mocha Blue app icon
install_data (
  'katnista-dark/scalable/apps/org.katnista.Katnista.svg',
  rename: 'org.katnista.Katnista.svg',
  install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data (
  'katnista-dark/scalable/apps/org.katnista.Katnista.svg',
  rename: 'katnista.svg',
  install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data (
  'katnista-dark/scalable/apps/org.katnista.Katnista.svg',
  rename: 'katnista.svg',
  install_dir: theme_iconsdir / 'katnista-dark/scalable/apps')
