# SPDX-FileCopyrightText: © 2021 Alexandros Theodotou <alex@zrythm.org>
# SPDX-License-Identifier: LicenseRef-ZrythmLicense

# Install Katnista Catppuccin Mocha Blue CSS theme (default & sole theme)
install_data (
  'katnista-mocha-blue.css',
  install_dir: themes_css_dir,
  )

# Keep fallback theme file installed for backward compatibility
css_theme_names = [
  'zrythm',
  ]
foreach css_theme_name : css_theme_names
  css_theme_file = '@0@-theme.css'.format (css_theme_name)
  if fs.exists (css_theme_file)
    install_data (
      css_theme_file,
      install_dir: themes_css_dir,
      )
  else
    sassc = find_program ('sassc')
    css_theme_file = custom_target (
      '@0@-theme-css'.format (css_theme_name),
      input: '@0@/theme.scss'.format (css_theme_name),
      output: css_theme_file,
      command: [
        sassc, '--sass', '--omit-map-comment',
        '--style', 'nested',
        '@INPUT@', '@OUTPUT@',
        ],
      install: true,
      install_dir: themes_css_dir,
      )
  endif
endforeach
