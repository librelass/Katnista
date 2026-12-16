// SPDX-FileCopyrightText: © 2019-2022 Alexandros Theodotou <alex@zrythm.org>
// SPDX-License-Identifier: LicenseRef-ZrythmLicense

#include "zrythm-config.h"

/* auto-generated */
#include "gui/widgets/dialogs/about_dialog.h"
#include "utils/resources.h"
#include "zrythm.h"

#include <adwaita.h>
#include <glib/gi18n.h>

#include "src/translators.h"

/**
 * Creates and displays the about dialog.
 */
GtkWindow *
about_dialog_widget_new (GtkWindow * parent)
{
  const char * artists[] = {
    "LibreLass", "Alexandros Theodotou <alex@zrythm.org>", "Daniel Peterson",
    "Carlos Han (C.K. Design)", NULL
  };
  const char * authors[] = {
    "LibreLass", "Alexandros Theodotou <alex@zrythm.org>", "Miró Allard",
    "Ryan Gonzalez", "Sascha Bast <sash@mischkonsum.org>", "Georg Krause", NULL
  };
  const char * documenters[] = {
    "Alexandros Theodotou <alex@zrythm.org>", NULL
  };
  const char * translators = TRANSLATORS_STR;

  char * version = zrythm_get_version (true);
  char * sys_nfo = zrythm_get_system_info ();

  AdwAboutWindow * dialog = ADW_ABOUT_WINDOW (adw_about_window_new_from_appdata (
    RESOURCES_PATH_TOP "/org.katnista.Katnista.appdata.xml", RELEASE_VERSION));

  adw_about_window_set_application_name (dialog, PROGRAM_NAME);
  adw_about_window_set_application_icon (dialog, "org.katnista.Katnista");
  adw_about_window_set_artists (dialog, artists);
  adw_about_window_set_developers (dialog, authors);
  adw_about_window_set_documenters (dialog, documenters);
  adw_about_window_set_translator_credits (dialog, translators);
  adw_about_window_set_copyright (
    dialog,
    "Copyright © " COPYRIGHT_YEARS " " COPYRIGHT_NAME
    "\nDerived from Zrythm v1.0.0 © Alexandros Theodotou and contributors (AGPL-3.0-or-later)"
    "\nIntegrates Carla © Filipe Coelho (falkTX) and contributors (GPL-2.0-or-later)");
  adw_about_window_set_comments (
    dialog, _ ("Katnista — Linux x86-64 Digital Audio Workstation (derived from Zrythm v1.0.0)"));
  adw_about_window_set_debug_info (dialog, sys_nfo);
  adw_about_window_set_version (dialog, version);

  gtk_window_set_transient_for (GTK_WINDOW (dialog), parent);
  gtk_window_set_modal (GTK_WINDOW (dialog), true);

  g_free (version);
  g_free (sys_nfo);

  return GTK_WINDOW (dialog);
}
