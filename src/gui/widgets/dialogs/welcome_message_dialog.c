// SPDX-FileCopyrightText: © 2022-2023 Alexandros Theodotou <alex@zrythm.org>
// SPDX-License-Identifier: LicenseRef-ZrythmLicense

#include "zrythm-config.h"

#include "gui/widgets/dialogs/welcome_message_dialog.h"
#include "utils/gtk.h"
#include "utils/resources.h"
#include "zrythm.h"

#include <glib/gi18n.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
/**
 * Creates and returns the welcome dialog.
 */
AdwMessageDialog *
welcome_message_dialog_new (GtkWindow * parent)
{
  GString * gstr = g_string_new (NULL);

  g_string_append (gstr, "<big><b>%s</b></big>\n\n");

  char * getting_started_guide = g_strdup_printf (
    _ ("If this is your first time using Katnista, "
       "explore the timeline, mixer, Carla plugin host, and built-in "
       "Katnista Vocal Tune editor."));
  g_string_append_printf (gstr, "%s\n\n", getting_started_guide);
  g_free (getting_started_guide);

  /* copyright & derived-work attribution line */
  g_string_append_printf (
    gstr, "%s\n%s",
    "© " COPYRIGHT_YEARS " " COPYRIGHT_NAME ".",
    "Derived from Zrythm v1.0.0 (AGPL-3.0-or-later) and Carla (GPL-2.0-or-later).");

  char * str = g_string_free (gstr, false);

  AdwMessageDialog * dialog =
    ADW_MESSAGE_DIALOG (adw_message_dialog_new (NULL, _ ("Welcome"), NULL));
  adw_message_dialog_format_body_markup (
    dialog, str, _ ("Welcome to Katnista"));
  gtk_window_set_icon_name (GTK_WINDOW (dialog), "org.katnista.Katnista");

  adw_message_dialog_add_responses (
    ADW_MESSAGE_DIALOG (dialog), "ok", _ ("_OK"), NULL);

  adw_message_dialog_set_default_response (ADW_MESSAGE_DIALOG (dialog), "ok");
  adw_message_dialog_set_close_response (ADW_MESSAGE_DIALOG (dialog), "ok");

  gtk_window_set_transient_for (GTK_WINDOW (dialog), parent);
  gtk_window_set_modal (GTK_WINDOW (dialog), true);

  g_free (str);

  return dialog;
}
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma GCC diagnostic pop
