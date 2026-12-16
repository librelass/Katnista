// SPDX-FileCopyrightText: © 2018-2021 Alexandros Theodotou <alex@zrythm.org>
// SPDX-License-Identifier: LicenseRef-ZrythmLicense

#include "zrythm-config.h"

#include "stage2_verify.h"
#include "stage3_verify.h"
#include "utils/log.h"
#include "zrythm_app.h"

#include "ext/whereami/whereami.h"

#include <fontconfig/fontconfig.h>
#include <stdlib.h>

#include <gtk/gtk.h>

static void
register_private_fonts (void)
{
  char * font_dir = NULL;
  int    dirname_length = 0;
  int    length = wai_getExecutablePath (NULL, 0, &dirname_length);
  if (length > 0)
    {
      char * exe_path = (char *) g_malloc ((gsize) length + 1);
      wai_getExecutablePath (exe_path, length, &dirname_length);
      exe_path[length] = '\0';
      char * bin_dir = g_path_get_dirname (exe_path);
      char * prefix_dir = g_path_get_dirname (bin_dir);
      char * rel_fonts = g_build_filename (
        prefix_dir, "share", "fonts", PROGRAM_NAME_LOWERCASE, "GoogleSansFlex",
        NULL);
      if (g_file_test (rel_fonts, G_FILE_TEST_IS_DIR))
        {
          font_dir = rel_fonts;
        }
      else
        {
          g_free (rel_fonts);
        }
      g_free (prefix_dir);
      g_free (bin_dir);
      g_free (exe_path);
    }

  if (!font_dir)
    {
      const char * fallback =
        CONFIGURE_DATADIR "/fonts/" PROGRAM_NAME_LOWERCASE "/GoogleSansFlex";
      if (g_file_test (fallback, G_FILE_TEST_IS_DIR))
        {
          font_dir = g_strdup (fallback);
        }
    }

  if (!font_dir)
    {
      g_warning ("GoogleSansFlex private font directory not found");
      return;
    }

  const char * ttf_files[] = {
    "GoogleSansFlex-Regular.ttf",
    "GoogleSansFlex-Bold.ttf",
  };
  int registered = 0;
  for (size_t i = 0; i < G_N_ELEMENTS (ttf_files); i++)
    {
      char * ttf_path = g_build_filename (font_dir, ttf_files[i], NULL);
      if (g_file_test (ttf_path, G_FILE_TEST_IS_REGULAR))
        {
          if (FcConfigAppFontAddFile (NULL, (const FcChar8 *) ttf_path))
            {
              g_message (
                "Registered private font via FcConfigAppFontAddFile: %s",
                ttf_path);
              registered++;
            }
          else
            {
              g_warning (
                "FcConfigAppFontAddFile failed for: %s", ttf_path);
            }
        }
      else
        {
          g_warning ("Bundled font file missing: %s", ttf_path);
        }
      g_free (ttf_path);
    }

  if (registered > 0)
    {
      FcConfigBuildFonts (NULL);
    }

  g_free (font_dir);
}

/**
 * Application entry point.
 */
int
main (int argc, char ** argv)
{
  /* Safe Intel/AMD software graphics default: use Cairo GSK renderer unless
   * the user explicitly overrides GSK_RENDERER. */
  g_setenv ("GSK_RENDERER", "cairo", FALSE);

  /* Auto-locate bundled/staged GSettings schemas if GSETTINGS_SCHEMA_DIR is
   * not already set in the environment. */
  if (!g_getenv ("GSETTINGS_SCHEMA_DIR"))
    {
      int dirname_length = 0;
      int length = wai_getExecutablePath (NULL, 0, &dirname_length);
      if (length > 0)
        {
          char * exe_path = (char *) g_malloc ((gsize) length + 1);
          wai_getExecutablePath (exe_path, length, &dirname_length);
          exe_path[length] = '\0';
          char * bin_dir = g_path_get_dirname (exe_path);
          char * prefix_dir = g_path_get_dirname (bin_dir);
          char * rel_schemas =
            g_build_filename (prefix_dir, "share", "glib-2.0", "schemas", NULL);
          char * compiled =
            g_build_filename (rel_schemas, "gschemas.compiled", NULL);
          if (g_file_test (compiled, G_FILE_TEST_IS_REGULAR))
            {
              g_setenv ("GSETTINGS_SCHEMA_DIR", rel_schemas, FALSE);
            }
          else if (g_file_test (GSCHEMAS_DIR "/gschemas.compiled", G_FILE_TEST_IS_REGULAR))
            {
              g_setenv ("GSETTINGS_SCHEMA_DIR", GSCHEMAS_DIR, FALSE);
            }
          g_free (compiled);
          g_free (rel_schemas);
          g_free (prefix_dir);
          g_free (bin_dir);
          g_free (exe_path);
        }
    }

  LOG = log_new ();

  /* Register bundled static Google Sans Flex TTFs before GTK/Pango resolves fonts. */
  register_private_fonts ();

  for (int i = 1; i < argc; i++)
    {
      if (strcmp (argv[i], "--verify-stage2") == 0)
        {
          int vret = stage2_verify_run ();
          log_free (LOG);
          return vret;
        }
      if (strcmp (argv[i], "--verify-stage3") == 0)
        {
          int vret = stage3_verify_run ();
          log_free (LOG);
          return vret;
        }
      if (strcmp (argv[i], "--bench-audio-file") == 0 && i + 1 < argc)
        {
          int bret = stage3_bench_audio_file (argv[i + 1]);
          log_free (LOG);
          return bret;
        }
    }

  /* send activate signal */
  zrythm_app = zrythm_app_new (argc, (const char **) argv);

  int ret = g_application_run (G_APPLICATION (zrythm_app), argc, argv);
  g_object_unref (zrythm_app);

  log_free (LOG);

  return ret;
}
