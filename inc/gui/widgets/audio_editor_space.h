// SPDX-FileCopyrightText: © 2019, 2022 Alexandros Theodotou <alex@zrythm.org>
// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * \file
 *
 * Audio editor space.
 */

#ifndef __GUI_WIDGETS_AUDIO_EDITOR_SPACE_H__
#define __GUI_WIDGETS_AUDIO_EDITOR_SPACE_H__

#include <gtk/gtk.h>

#include "dsp/vocal_tune.h"

#define AUDIO_EDITOR_SPACE_WIDGET_TYPE (audio_editor_space_widget_get_type ())
G_DECLARE_FINAL_TYPE (
  AudioEditorSpaceWidget,
  audio_editor_space_widget,
  Z,
  AUDIO_EDITOR_SPACE_WIDGET,
  GtkBox)

typedef struct _ArrangerWidget  ArrangerWidget;
typedef struct _VocalTuneWidget VocalTuneWidget;
typedef struct ZRegion          ZRegion;

/**
 * @addtogroup widgets
 *
 * @{
 */

#define MW_AUDIO_EDITOR_SPACE MW_CLIP_EDITOR_INNER->audio_editor_space

typedef struct _AudioEditorSpaceWidget
{
  GtkBox parent_instance;

  GtkBox *          left_box;
  ArrangerWidget *  arranger;
  GtkBox *          work_area_box;

  /* Inline Waveform | Vocal Tune mode switcher & embedded Vocal Tune editor */
  GtkToggleButton * mode_waveform_btn;
  GtkToggleButton * mode_vocal_tune_btn;
  GtkButton *       mode_popout_btn;
  GtkStack *        mode_stack;
  VocalTuneWidget * vocal_tune;
} AudioEditorSpaceWidget;

void
audio_editor_space_widget_setup (AudioEditorSpaceWidget * self);

void
audio_editor_space_widget_update_size_group (
  AudioEditorSpaceWidget * self,
  int                      visible);

void
audio_editor_space_widget_refresh (AudioEditorSpaceWidget * self);

/**
 * Switches the embedded Audio Clip Editor directly into Katnista Vocal Tune
 * for the given audio region and mode.
 */
void
audio_editor_space_widget_open_vocal_tune (
  AudioEditorSpaceWidget * self,
  ZRegion *                region,
  VocalTuneMode            mode,
  bool                     force_mode);

/**
 * @}
 */

#endif
