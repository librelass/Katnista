// SPDX-FileCopyrightText: © 2019, 2022 Alexandros Theodotou <alex@zrythm.org>
// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "dsp/channel.h"
#include "dsp/region.h"
#include "dsp/track.h"
#include "gui/backend/clip_editor.h"
#include "gui/widgets/arranger.h"
#include "gui/widgets/audio_arranger.h"
#include "gui/widgets/audio_editor_space.h"
#include "gui/widgets/bot_dock_edge.h"
#include "gui/widgets/center_dock.h"
#include "gui/widgets/clip_editor.h"
#include "gui/widgets/clip_editor_inner.h"
#include "gui/widgets/color_area.h"
#include "gui/widgets/editor_ruler.h"
#include "gui/widgets/main_window.h"
#include "gui/widgets/ruler.h"
#include "gui/widgets/vocal_tune_widget.h"
#include "project.h"
#include "utils/gtk.h"
#include "utils/resources.h"
#include "zrythm_app.h"

#include <glib/gi18n.h>

G_DEFINE_TYPE (AudioEditorSpaceWidget, audio_editor_space_widget, GTK_TYPE_BOX)

/* When Vocal Tune is activated, give the bottom dock at least 50% of the
 * window height so the canvas plot stays >= 150 px tall. */
static void
ensure_vocal_tune_dock_height (void)
{
  if (!MAIN_WINDOW || !MW_CENTER_DOCK || !MW_CENTER_DOCK->dock)
    return;
  int dw = 0, dh = 0;
  gtk_window_get_default_size (GTK_WINDOW (MAIN_WINDOW), &dw, &dh);
  int win_h = (dh > 0) ? dh : gtk_widget_get_height (GTK_WIDGET (MAIN_WINDOW));
  if (win_h <= 0)
    win_h = 768;
  int target = MAX (280, win_h / 2);
  panel_dock_set_reveal_bottom (MW_CENTER_DOCK->dock, TRUE);
  panel_dock_set_bottom_height (MW_CENTER_DOCK->dock, target);
}

static void
sync_embedded_vt_chrome (AudioEditorSpaceWidget * self)
{
  bool vt_visible =
    self->mode_stack
    && g_strcmp0 (gtk_stack_get_visible_child_name (self->mode_stack), "vocal_tune")
         == 0;
  /* Reclaim the external mode-bar row when Vocal Tune is active (merged into VT row 1). */
  if (self->mode_popout_btn)
    {
      GtkWidget * mode_bar = gtk_widget_get_parent (GTK_WIDGET (self->mode_popout_btn));
      if (mode_bar)
        gtk_widget_set_visible (mode_bar, !vt_visible);
      /* External Pop Out stays hidden; VT row 1 provides it when embedded. */
      gtk_widget_set_visible (GTK_WIDGET (self->mode_popout_btn), FALSE);
    }
  if (MAIN_WINDOW && MW_CLIP_EDITOR_INNER)
    clip_editor_inner_widget_set_vocal_tune_chrome (
      MW_CLIP_EDITOR_INNER, vt_visible);
}

static void
on_mode_popout_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  AudioEditorSpaceWidget * self = Z_AUDIO_EDITOR_SPACE_WIDGET (user_data);
  ZRegion * r =
    self->vocal_tune ? vocal_tune_widget_get_region (self->vocal_tune) : NULL;
  if (!r && PROJECT && CLIP_EDITOR)
    r = clip_editor_get_region (CLIP_EDITOR);
  if (!r || r->id.type != REGION_TYPE_AUDIO)
    return;
  VocalTuneMode m =
    r->vocal_tune ? vocal_tune_get_mode (r->vocal_tune) : VOCAL_TUNE_MODE_PITCH_AND_TIME;
  vocal_tune_open_popout_window (
    r, m, false, MAIN_WINDOW ? GTK_WINDOW (MAIN_WINDOW) : NULL);
}

static void
on_embedded_vt_close (void * user_data)
{
  AudioEditorSpaceWidget * self = Z_AUDIO_EDITOR_SPACE_WIDGET (user_data);
  if (self->mode_waveform_btn)
    gtk_toggle_button_set_active (self->mode_waveform_btn, TRUE);
  if (self->mode_stack)
    gtk_stack_set_visible_child_name (self->mode_stack, "waveform");
  sync_embedded_vt_chrome (self);
}

static void
on_mode_btn_toggled (GtkToggleButton * btn, gpointer user_data)
{
  AudioEditorSpaceWidget * self = Z_AUDIO_EDITOR_SPACE_WIDGET (user_data);
  if (!gtk_toggle_button_get_active (btn) || !self->mode_stack)
    return;

  if (btn == self->mode_vocal_tune_btn)
    {
      ZRegion * r =
        (PROJECT && CLIP_EDITOR) ? clip_editor_get_region (CLIP_EDITOR) : NULL;
      if (r && r->id.type == REGION_TYPE_AUDIO && self->vocal_tune)
        {
          vocal_tune_widget_set_region (
            self->vocal_tune, r, VOCAL_TUNE_MODE_PITCH_AND_TIME, false);
        }
      gtk_stack_set_visible_child_name (self->mode_stack, "vocal_tune");
      ensure_vocal_tune_dock_height ();
    }
  else
    {
      gtk_stack_set_visible_child_name (self->mode_stack, "waveform");
    }
  sync_embedded_vt_chrome (self);
}

void
audio_editor_space_widget_update_size_group (
  AudioEditorSpaceWidget * self,
  int                      visible)
{
  clip_editor_inner_widget_add_to_left_of_ruler_sizegroup (
    MW_CLIP_EDITOR_INNER, GTK_WIDGET (self->left_box), visible);
}

void
audio_editor_space_widget_refresh (AudioEditorSpaceWidget * self)
{
  if (!self->vocal_tune || !PROJECT || !CLIP_EDITOR)
    return;
  ZRegion * r = clip_editor_get_region (CLIP_EDITOR);
  if (
    r && r->id.type == REGION_TYPE_AUDIO && self->mode_stack
    && g_strcmp0 (gtk_stack_get_visible_child_name (self->mode_stack), "vocal_tune")
         == 0)
    {
      vocal_tune_widget_set_region (
        self->vocal_tune, r, VOCAL_TUNE_MODE_PITCH_AND_TIME, false);
    }
  sync_embedded_vt_chrome (self);
}

void
audio_editor_space_widget_open_vocal_tune (
  AudioEditorSpaceWidget * self,
  ZRegion *                region,
  VocalTuneMode            mode,
  bool                     force_mode)
{
  g_return_if_fail (Z_IS_AUDIO_EDITOR_SPACE_WIDGET (self));
  if (self->vocal_tune && region && region->id.type == REGION_TYPE_AUDIO)
    {
      vocal_tune_widget_set_region (self->vocal_tune, region, mode, force_mode);
    }
  if (self->mode_vocal_tune_btn)
    gtk_toggle_button_set_active (self->mode_vocal_tune_btn, TRUE);
  ensure_vocal_tune_dock_height ();
  if (self->mode_stack)
    gtk_stack_set_visible_child_name (self->mode_stack, "vocal_tune");
  sync_embedded_vt_chrome (self);
}

void
audio_editor_space_widget_setup (AudioEditorSpaceWidget * self)
{
  if (self->arranger)
    {
      arranger_widget_setup (
        Z_ARRANGER_WIDGET (self->arranger), ARRANGER_WIDGET_TYPE_AUDIO,
        SNAP_GRID_EDITOR);
    }

  audio_editor_space_widget_refresh (self);
}

static void
audio_editor_space_widget_init (AudioEditorSpaceWidget * self)
{
  gtk_widget_init_template (GTK_WIDGET (self));

  gtk_orientable_set_orientation (GTK_ORIENTABLE (self), GTK_ORIENTATION_VERTICAL);
  gtk_widget_set_hexpand (GTK_WIDGET (self->arranger), true);
  gtk_widget_set_vexpand (GTK_WIDGET (self->arranger), true);
  self->arranger->type = ARRANGER_WIDGET_TYPE_AUDIO;

  /* Add inline Waveform | Vocal Tune switcher bar + stack */
  GtkWidget * mode_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class (mode_bar, "vt-mode-bar");

  GtkWidget * seg = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (seg, "linked");
  gtk_widget_add_css_class (seg, "vt-linked");
  self->mode_waveform_btn =
    GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Waveform"));
  self->mode_vocal_tune_btn =
    GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Vocal Tune"));
  gtk_toggle_button_set_group (self->mode_vocal_tune_btn, self->mode_waveform_btn);
  gtk_toggle_button_set_active (self->mode_waveform_btn, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (self->mode_waveform_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->mode_vocal_tune_btn), "vt-btn");
  g_signal_connect (
    self->mode_waveform_btn, "toggled", G_CALLBACK (on_mode_btn_toggled), self);
  g_signal_connect (
    self->mode_vocal_tune_btn, "toggled", G_CALLBACK (on_mode_btn_toggled), self);
  gtk_box_append (GTK_BOX (seg), GTK_WIDGET (self->mode_waveform_btn));
  gtk_box_append (GTK_BOX (seg), GTK_WIDGET (self->mode_vocal_tune_btn));
  gtk_box_append (GTK_BOX (mode_bar), seg);

  GtkWidget * mode_spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (mode_spacer, TRUE);
  gtk_box_append (GTK_BOX (mode_bar), mode_spacer);

  self->mode_popout_btn = GTK_BUTTON (gtk_button_new_with_label ("Pop Out"));
  gtk_widget_add_css_class (GTK_WIDGET (self->mode_popout_btn), "vt-btn");
  gtk_widget_set_tooltip_text (
    GTK_WIDGET (self->mode_popout_btn),
    "Open Katnista Vocal Tune in a full-size resizable window");
  g_signal_connect (
    self->mode_popout_btn, "clicked", G_CALLBACK (on_mode_popout_clicked), self);
  gtk_widget_set_visible (GTK_WIDGET (self->mode_popout_btn), FALSE);
  gtk_box_append (GTK_BOX (mode_bar), GTK_WIDGET (self->mode_popout_btn));

  /* Reparent work_area_box inside mode_stack alongside embedded VocalTuneWidget */
  g_object_ref (self->work_area_box);
  gtk_box_remove (GTK_BOX (self), GTK_WIDGET (self->work_area_box));

  gtk_box_append (GTK_BOX (self), mode_bar);

  self->mode_stack = GTK_STACK (gtk_stack_new ());
  gtk_stack_set_transition_type (self->mode_stack, GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_stack_set_hhomogeneous (self->mode_stack, FALSE);
  gtk_stack_set_vhomogeneous (self->mode_stack, FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (self->mode_stack), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self->mode_stack), TRUE);

  gtk_stack_add_named (self->mode_stack, GTK_WIDGET (self->work_area_box), "waveform");
  g_object_unref (self->work_area_box);

  self->vocal_tune = vocal_tune_widget_new (false);
  vocal_tune_widget_set_close_callback (self->vocal_tune, on_embedded_vt_close, self);
  vocal_tune_widget_set_show_waveform_callback (self->vocal_tune, on_embedded_vt_close, self);
  g_object_set_data (G_OBJECT (self), "vocal_tune_widget", self->vocal_tune);
  gtk_stack_add_named (self->mode_stack, GTK_WIDGET (self->vocal_tune), "vocal_tune");

  gtk_stack_set_visible_child_name (self->mode_stack, "waveform");
  gtk_box_append (GTK_BOX (self), GTK_WIDGET (self->mode_stack));
}

static void
audio_editor_space_widget_class_init (AudioEditorSpaceWidgetClass * _klass)
{
  GtkWidgetClass * klass = GTK_WIDGET_CLASS (_klass);
  resources_set_class_template (klass, "audio_editor_space.ui");

#define BIND_CHILD(x) \
  gtk_widget_class_bind_template_child (klass, AudioEditorSpaceWidget, x)

  BIND_CHILD (work_area_box);
  BIND_CHILD (left_box);
  BIND_CHILD (arranger);
}
