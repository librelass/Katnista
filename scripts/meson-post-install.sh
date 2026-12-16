#!/usr/bin/env sh
#
# SPDX-FileCopyrightText: © 2019-2021 Alexandros Theodotou <alex@zrythm.org>
# SPDX-License-Identifier: LicenseRef-ZrythmLicense

prefix="$MESON_INSTALL_DESTDIR_PREFIX"
datadir="$prefix/share"
schemadir="$datadir/glib-2.0/schemas"
fontsdir="$datadir/fonts/zrythm"
desktop_db_dir="$datadir/applications"
mime_dir="$datadir/mime"
doc_dir="$datadir/doc/zrythm"

if [ ! "$DESTDIR" ]; then
  if [ -d "$schemadir" ]; then
    echo "Compiling gsettings schemas..."
    glib-compile-schemas "$schemadir"
  fi

  if command -v gtk-update-icon-cache >/dev/null 2>&1 && [ -d "$datadir/icons/hicolor" ]; then
    echo "Updating icon cache..."
    touch "$datadir/icons/hicolor"
    gtk-update-icon-cache -q "$datadir/icons/hicolor" || true
  fi

  if command -v update-mime-database >/dev/null 2>&1 && [ -d "$mime_dir" ]; then
    echo "Updating MIME database..."
    update-mime-database "$mime_dir" || true
  fi

  if command -v update-desktop-database >/dev/null 2>&1; then
    echo "Updating desktop database..."
    if [ ! -e "$desktop_db_dir" ]; then
      mkdir -p "$desktop_db_dir"
    fi
    update-desktop-database -q "$desktop_db_dir" || true
  fi
fi
