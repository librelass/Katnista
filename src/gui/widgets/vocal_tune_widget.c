// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "zrythm-config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/audio_region.h"
#include "dsp/clip.h"
#include "dsp/engine.h"
#include "dsp/position.h"
#include "dsp/region.h"
#include "dsp/tempo_track.h"
#include "dsp/track.h"
#include "dsp/transport.h"
#include "dsp/vocal_tune.h"
#include "dsp/vocal_tune_integration.h"
#include "gui/widgets/main_window.h"
#include "gui/widgets/vocal_tune_widget.h"
#include "project.h"
#include "utils/dialogs.h"

#include <adwaita.h>
#include <cairo.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>

#define VT_KEYBED_WIDTH 46.0
#define VT_RULER_HEIGHT 24.0
#define VT_MIN_MIDI 36.0 /* C2 */
#define VT_MAX_MIDI 84.0 /* C6 */

typedef enum VtToolMode
{
  VT_TOOL_SELECT = 0,
  VT_TOOL_SPLIT = 1,
  VT_TOOL_ERASE = 2,
} VtToolMode;

typedef enum VtDragKind
{
  VT_DRAG_NONE = 0,
  VT_DRAG_NOTE_PITCH,
  VT_DRAG_BOX_SELECT,
  VT_DRAG_ANCHOR,
  VT_DRAG_RULER,
  VT_DRAG_OVERVIEW,
} VtDragKind;

typedef struct VtSliderRow
{
  GtkWidget *       box;
  GtkWidget *       label;
  GtkScale *        scale;
  GtkWidget *       val_btn;
  GtkWidget *       val_entry;
  GtkStack *        val_stack;
  double            min_val;
  double            max_val;
  double            def_val;
  double            step;
  int               decimals;
  const char *      unit;
  int               field_id; /* -1 = Note Sensitivity, -2 = Global Vol, else VocalTuneParamField */
  VocalTuneWidget * owner;
} VtSliderRow;

struct _VocalTuneWidget
{
  GtkBox parent_instance;

  bool             is_popout;
  ZRegion *        region;
  VocalTuneCloseCb close_cb;
  void *           close_cb_data;
  VocalTuneShowWaveformCb show_waveform_cb;
  void *                  show_waveform_cb_data;

  bool       syncing_ui;
  VtToolMode tool;

  /* Viewport state */
  double view_start_norm; /* 0..1 of clip duration */
  double view_span_norm;  /* 0.02..1.0 of clip duration */
  double view_top_midi;   /* highest visible MIDI note */
  double view_midi_span;  /* visible semitone height (8..48) */
  bool   show_full_clip;  /* false = Region window, true = Full File */

  /* Drag state */
  VtDragKind drag_kind;
  double     drag_start_x;
  double     drag_start_y;
  double     drag_cur_x;
  double     drag_cur_y;
  double     drag_last_semi_applied;
  size_t     drag_anchor_idx;
  double     drag_overview_start_norm;
  bool       drag_undo_pushed;

  /* Presets & user prefs */
  VocalTuneUserPrefs prefs;
  VocalTunePreset *  presets;
  size_t             num_presets;

  /* Row 1 controls */
  GtkToggleButton * active_btn;
  GtkToggleButton * mode_pt_btn;
  GtkToggleButton * mode_to_btn;
  GtkButton *       undo_btn;
  GtkButton *       redo_btn;
  GtkToggleButton * tool_select_btn;
  GtkToggleButton * tool_split_btn;
  GtkToggleButton * tool_erase_btn;
  GtkButton *       select_all_btn;
  GtkDropDown *     key_dd;
  GtkDropDown *     scale_dd;
  GtkDropDown *     snap_dd;
  GtkButton *       detect_key_btn;
  GtkToggleButton * eng_r3_btn;
  GtkToggleButton * eng_psola_btn;
  GtkToggleButton * sibilance_btn;
  GtkButton *       popout_btn;
  GtkButton *       close_btn;
  GtkWidget *       view_mode_grp;
  GtkWidget *       view_mode_sep;

  /* Row 2 controls (Presets, Actions & Inline Settings — ZERO overflow menus!) */
  GtkDropDown *     preset_dd;
  GtkButton *       save_preset_btn;
  GtkButton *       del_preset_btn;
  GtkButton *       reset_btn;
  GtkButton *       remove_btn;
  GtkButton *       clear_anchors_btn;
  GtkButton *       export_midi_btn;
  GtkButton *       commit_clip_btn;
  GtkToggleButton * pref_est_key_btn;
  GtkToggleButton * pref_no_corr_btn;
  GtkToggleButton * pref_last_preset_btn;
  GtkToggleButton * pref_follow_btn;
  GtkDropDown *     pref_auto_anchors_dd;

  /* Center interactive canvas + right parameter inspector */
  GtkDrawingArea *    canvas;
  GtkScrolledWindow * insp_scroll;
  GtkWidget *         inspector_pitch_box;
  GtkWidget *         inspector_tone_box;
  GtkWidget *         inspector_vib_box;
  VtSliderRow         sliders[11];

  /* Bottom mini-bar & overview scrollpad */
  GtkButton *      play_start_btn;
  GtkButton *      play_cursor_btn;
  GtkButton *      stop_btn;
  GtkLabel *       time_label;
  GtkLabel *       bbt_label;
  GtkDrawingArea * overview;
  GtkButton *      zoom_h_out_btn;
  GtkButton *      zoom_h_in_btn;
  GtkButton *      zoom_v_out_btn;
  GtkButton *      zoom_v_in_btn;
  GtkButton *      fit_btn;
  GtkToggleButton * scope_region_btn;
  GtkToggleButton * scope_full_btn;

  guint tick_timer_id;
  bool  play_icon_rolling;
};

G_DEFINE_TYPE (VocalTuneWidget, vocal_tune_widget, GTK_TYPE_BOX)

static GtkWindow *       g_popout_win = NULL;
static VocalTuneWidget * g_popout_widget = NULL;

/* --- Catppuccin Mocha Blue Cairo color helpers --- */
static inline void
c_crust (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.067, 0.067, 0.106, a); /* #11111b */
}
static inline void
c_mantle (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.094, 0.094, 0.145, a); /* #181825 */
}
static inline void
c_base (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.118, 0.118, 0.180, a); /* #1e1e2e */
}
static inline void
c_surface0 (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.192, 0.196, 0.267, a); /* #313244 */
}
static inline void
c_surface1 (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.271, 0.278, 0.353, a); /* #45475a */
}
static inline void
c_surface2 (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.345, 0.357, 0.439, a); /* #585b70 */
}
static inline void
c_overlay0 (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.424, 0.439, 0.525, a); /* #6c7086 */
}
static inline void
c_subtext0 (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.651, 0.678, 0.784, a); /* #a6adc8 */
}
static inline void
c_text (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.804, 0.839, 0.957, a); /* #cdd6f4 */
}
static inline void
c_blue (cairo_t * cr, double a)
{
  cairo_set_source_rgba (cr, 0.537, 0.706, 0.980, a); /* #89b4fa */
}

static bool
is_black_key (int midi)
{
  int pc = ((midi % 12) + 12) % 12;
  return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

static void
redraw_all (VocalTuneWidget * self)
{
  if (self->canvas)
    gtk_widget_queue_draw (GTK_WIDGET (self->canvas));
  if (self->overview)
    gtk_widget_queue_draw (GTK_WIDGET (self->overview));
}

static void
trigger_async_render (VocalTuneWidget * self)
{
  if (!self->region || !self->region->vocal_tune)
    return;
  vocal_tune_recompute_pitch_curve (self->region->vocal_tune);
  vocal_tune_request_render_async (self->region->vocal_tune);
  redraw_all (self);
}

static void
save_user_prefs (VocalTuneWidget * self)
{
  char * path = vocal_tune_default_presets_path ();
  vocal_tune_prefs_save (path, &self->prefs, self->presets, self->num_presets);
  g_free (path);
}

/* --- Coordinate conversion helpers --- */
static double
canvas_left_x (VocalTuneWidget * self)
{
  if (
    self->region && self->region->vocal_tune
    && vocal_tune_get_mode (self->region->vocal_tune) == VOCAL_TUNE_MODE_TIME_ONLY)
    {
      return 0.0;
    }
  return VT_KEYBED_WIDTH;
}

static double
vt_min_span_norm (VocalTuneWidget * self)
{
  if (!self || !self->region || !self->region->vocal_tune)
    return 0.001;
  size_t total = vocal_tune_get_source_frames (self->region->vocal_tune);
  uint32_t sr = vocal_tune_get_sample_rate (self->region->vocal_tune);
  if (total == 0 || sr == 0)
    return 0.001;
  return CLAMP (0.5 * (double) sr / (double) total, 0.0005, 1.0);
}

static double
vt_pick_time_step (VocalTuneWidget * self, double plot_w_px)
{
  if (!self || !self->region || !self->region->vocal_tune)
    return 1.0;
  size_t total = vocal_tune_get_source_frames (self->region->vocal_tune);
  uint32_t sr = vocal_tune_get_sample_rate (self->region->vocal_tune);
  if (total == 0 || sr == 0)
    return 1.0;
  double total_sec = (double) total / (double) sr;
  double vis_sec = total_sec * self->view_span_norm;
  if (vis_sec <= 0.0)
    vis_sec = 1.0;
  double px_per_sec = plot_w_px / vis_sec;
  static const double steps[] = { 0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0 };
  for (size_t i = 0; i < sizeof (steps) / sizeof (steps[0]); i++)
    {
      if (steps[i] * px_per_sec >= 72.0)
        return steps[i];
    }
  return 120.0;
}

static void
vt_format_time_label (char * buf, size_t buf_sz, double seconds)
{
  if (seconds < 0.0) seconds = 0.0;
  if (seconds >= 60.0)
    {
      int m = (int) (seconds / 60.0);
      double s = seconds - (double) m * 60.0;
      /* show one decimal if needed */
      if (fabs (s - round (s)) < 0.01)
        snprintf (buf, buf_sz, "%d:%02d", m, (int) round (s));
      else
        snprintf (buf, buf_sz, "%d:%04.1f", m, s);
    }
  else
    {
      if (fabs (seconds - round (seconds)) < 0.001)
        snprintf (buf, buf_sz, "%.0f", seconds);
      else if (seconds < 10.0)
        snprintf (buf, buf_sz, "%.2g", seconds);
      else
        snprintf (buf, buf_sz, "%.1f", seconds);
    }
}

static void
vt_get_region_window (VocalTuneWidget *self, int64_t *out_start, int64_t *out_end)
{
  *out_start = 0;
  *out_end = 0;
  if (!self || !self->region)
    return;
  ZRegion * r = self->region;
  signed_frame_t clip_start = r->base.clip_start_pos.frames;
  signed_frame_t rlen = r->base.end_pos.frames - r->base.pos.frames;
  if (rlen < 0) rlen = 0;
  *out_start = (int64_t) clip_start;
  *out_end = (int64_t) clip_start + (int64_t) rlen;
  AudioClip * clip = audio_region_get_clip (r);
  if (clip)
    {
      if (*out_end > (int64_t) clip->num_frames) *out_end = (int64_t) clip->num_frames;
      if (*out_start < 0) *out_start = 0;
      if (*out_end < *out_start) *out_end = *out_start;
    }
}

static void
vt_fit_scope (VocalTuneWidget * self)
{
  if (!self || !self->region || !self->region->vocal_tune)
    return;
  KatnistaVocalTuneState * st = self->region->vocal_tune;
  size_t total = vocal_tune_get_source_frames (st);
  if (total == 0)
    return;
  uint32_t sr = vocal_tune_get_sample_rate (st);
  if (sr == 0)
    sr = 48000;

  int64_t start = 0;
  int64_t end = (int64_t) total;
  if (!self->show_full_clip)
    {
      vt_get_region_window (self, &start, &end);
      if (end <= start)
        {
          start = 0;
          end = (int64_t) total;
        }
    }

  self->view_start_norm =
    CLAMP ((double) start / (double) total, 0.0, 1.0);
  self->view_span_norm =
    CLAMP ((double) (end - start) / (double) total, 0.001, 1.0);
  if (self->view_start_norm + self->view_span_norm > 1.0)
    self->view_start_norm = MAX (0.0, 1.0 - self->view_span_norm);
}

static double
frame_to_x (VocalTuneWidget * self, int64_t target_frame, double canvas_w)
{
  if (!self->region || !self->region->vocal_tune)
    return 0.0;
  size_t total = vocal_tune_get_source_frames (self->region->vocal_tune);
  if (total == 0)
    return 0.0;
  double lx = canvas_left_x (self);
  double plot_w = MAX (1.0, canvas_w - lx);
  double norm = (double) target_frame / (double) total;
  return lx + ((norm - self->view_start_norm) / self->view_span_norm) * plot_w;
}

static int64_t
x_to_frame (VocalTuneWidget * self, double x, double canvas_w)
{
  if (!self->region || !self->region->vocal_tune)
    return 0;
  size_t total = vocal_tune_get_source_frames (self->region->vocal_tune);
  if (total == 0)
    return 0;
  double lx = canvas_left_x (self);
  double plot_w = MAX (1.0, canvas_w - lx);
  double norm = self->view_start_norm + ((x - lx) / plot_w) * self->view_span_norm;
  norm = CLAMP (norm, 0.0, 1.0);
  return (int64_t) llround (norm * (double) total);
}

static double
midi_to_y (VocalTuneWidget * self, double midi, double canvas_h)
{
  double plot_h = MAX (1.0, canvas_h - VT_RULER_HEIGHT);
  return VT_RULER_HEIGHT
         + ((self->view_top_midi - midi) / self->view_midi_span) * plot_h;
}

static double
y_to_midi (VocalTuneWidget * self, double y, double canvas_h)
{
  double plot_h = MAX (1.0, canvas_h - VT_RULER_HEIGHT);
  return self->view_top_midi
         - ((y - VT_RULER_HEIGHT) / plot_h) * self->view_midi_span;
}

static void
vt_fit_pitch_axis (VocalTuneWidget * self, int canvas_h)
{
  if (!self->region || !self->region->vocal_tune)
    {
      self->view_top_midi = 74.0;
      self->view_midi_span = 22.0;
      return;
    }
  KatnistaVocalTuneState * st = self->region->vocal_tune;
  const size_t             nn = vocal_tune_get_note_count (st);
  const VocalTuneNote *    notes = vocal_tune_get_notes (st);
  if (nn == 0 || !notes)
    return;

  /* Collect voiced note pitches in view (5th-95th percentile). */
  double  vals[1024];
  size_t  nvals = 0;
  size_t  total = vocal_tune_get_source_frames (st);
  double  v0 = self->view_start_norm * (double) total;
  double  v1 = (self->view_start_norm + self->view_span_norm) * (double) total;
  for (size_t i = 0; i < nn && nvals < 1024; i++)
    {
      if (notes[i].erased) continue;
      if (notes[i].avg_orig_midi <= 10.0) continue;
      /* in view? */
      if ((double) notes[i].end_frame < v0 || (double) notes[i].start_frame > v1)
        continue;
      vals[nvals++] = notes[i].target_midi;
      if (nvals < 1024) vals[nvals++] = notes[i].avg_orig_midi;
    }
  /* Fallback to all voiced notes if none in view. */
  if (nvals < 4)
    {
      nvals = 0;
      for (size_t i = 0; i < nn && nvals < 1024; i++)
        {
          if (notes[i].erased || notes[i].avg_orig_midi <= 10.0) continue;
          vals[nvals++] = notes[i].target_midi;
          if (nvals < 1024) vals[nvals++] = notes[i].avg_orig_midi;
        }
    }
  if (nvals == 0)
    return;

  /* sort small array (insertion sort) */
  for (size_t i = 1; i < nvals; i++)
    {
      double key = vals[i]; size_t j = i;
      while (j > 0 && vals[j - 1] > key) { vals[j] = vals[j - 1]; j--; }
      vals[j] = key;
    }
  size_t i5 = (size_t) ((double) (nvals - 1) * 0.05);
  size_t i95 = (size_t) ((double) (nvals - 1) * 0.95);
  double lo = vals[i5];
  double hi = vals[i95];
  if (hi < lo) { double t = lo; lo = hi; hi = t; }
  double span = (hi - lo) + 6.0;
  span = CLAMP (span, 12.0, 30.0);

  /* Enforce minimum 7 px per semitone row. */
  int h = canvas_h;
  if (h <= 0)
    h = gtk_widget_get_height (GTK_WIDGET (self->canvas));
  if (h <= 0)
    h = 300;
  double plot_h = MAX (1.0, (double) h - VT_RULER_HEIGHT);
  double max_span_for_px = plot_h / 7.0;
  if (max_span_for_px >= 8.0)
    span = MIN (span, max_span_for_px);
  span = CLAMP (span, 8.0, 48.0);

  double mid = 0.5 * (lo + hi);
  self->view_midi_span = span;
  self->view_top_midi = CLAMP (mid + span * 0.5, VT_MIN_MIDI + span, VT_MAX_MIDI);
}

static void
fit_view_to_clip (VocalTuneWidget * self)
{
  if (!self->region || !self->region->vocal_tune)
    {
      self->view_start_norm = 0.0;
      self->view_span_norm = 1.0;
      self->view_top_midi = 74.0;
      self->view_midi_span = 22.0;
      redraw_all (self);
      return;
    }
  vt_fit_scope (self);
  vt_fit_pitch_axis (self, -1);
  redraw_all (self);
}

static void
update_slider_row_display (VtSliderRow * row, double val, bool sensitive, bool show_na)
{
  gtk_widget_set_sensitive (row->box, sensitive);
  gtk_range_set_value (GTK_RANGE (row->scale), CLAMP (val, row->min_val, row->max_val));
  char buf[32];
  if (show_na)
    {
      snprintf (buf, sizeof (buf), "N/A");
    }
  else if (row->decimals == 0)
    {
      snprintf (buf, sizeof (buf), "%.0f%s", val, row->unit);
    }
  else
    {
      snprintf (buf, sizeof (buf), "%.*f%s", row->decimals, val, row->unit);
    }
  gtk_button_set_label (GTK_BUTTON (row->val_btn), buf);
}

static void
rebuild_preset_dropdown (VocalTuneWidget * self)
{
  GtkStringList * sl = gtk_string_list_new (NULL);
  for (size_t i = 0; i < self->num_presets; i++)
    {
      gtk_string_list_append (sl, self->presets[i].name);
    }
  gtk_drop_down_set_model (self->preset_dd, G_LIST_MODEL (sl));
  g_object_unref (sl);
}

/* --- Cairo Canvas Drawing --- */
static void
draw_canvas_cb (
  GtkDrawingArea * area,
  cairo_t *        cr,
  int              width,
  int              height,
  gpointer         user_data)
{
  (void) area;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);

  /* Background base */
  c_base (cr, 1.0);
  cairo_rectangle (cr, 0, 0, width, height);
  cairo_fill (cr);

  if (!self->region || !self->region->vocal_tune)
    {
      c_subtext0 (cr, 0.8);
      PangoLayout * pl = pango_cairo_create_layout (cr);
      PangoFontDescription * fd =
        pango_font_description_from_string ("Google Sans Flex 12");
      pango_layout_set_font_description (pl, fd);
      pango_layout_set_text (
        pl, "Select an audio clip to edit in Katnista Vocal Tune", -1);
      int tw = 0, th = 0;
      pango_layout_get_pixel_size (pl, &tw, &th);
      cairo_move_to (cr, (width - tw) * 0.5, (height - th) * 0.5);
      pango_cairo_show_layout (cr, pl);
      pango_font_description_free (fd);
      g_object_unref (pl);
      return;
    }

  KatnistaVocalTuneState * st = self->region->vocal_tune;
  const VocalTuneMode      mode = vocal_tune_get_mode (st);
  const bool               is_pt = (mode == VOCAL_TUNE_MODE_PITCH_AND_TIME);
  const double             lx = canvas_left_x (self);
  const double             plot_w = MAX (1.0, (double) width - lx);
  const double             plot_h = MAX (1.0, (double) height - VT_RULER_HEIGHT);
  const size_t             total_frames = vocal_tune_get_source_frames (st);
  const uint32_t           sr = vocal_tune_get_sample_rate (st);
  const uint32_t           channels = vocal_tune_get_channels (st);

  PangoLayout *          pl = pango_cairo_create_layout (cr);
  PangoFontDescription * fd_sm =
    pango_font_description_from_string ("Google Sans Flex 8.5");
  PangoFontDescription * fd_bold =
    pango_font_description_from_string ("Google Sans Flex Bold 8.5");
  pango_layout_set_font_description (pl, fd_sm);

  /* 1. Pitch grid rows (Pitch & Time mode) */
  if (is_pt)
    {
      int m_lo = (int) floor (self->view_top_midi - self->view_midi_span) - 1;
      int m_hi = (int) ceil (self->view_top_midi) + 1;
      for (int m = m_lo; m <= m_hi; m++)
        {
          double y0 = midi_to_y (self, (double) m + 0.5, height);
          double y1 = midi_to_y (self, (double) m - 0.5, height);
          if (y1 < VT_RULER_HEIGHT || y0 > height)
            continue;
          double cy0 = MAX (VT_RULER_HEIGHT, y0);
          double cy1 = MIN ((double) height, y1);
          bool   in_scale = vocal_tune_is_pitch_class_in_scale (st, m % 12);
          if (!in_scale)
            {
              c_mantle (cr, 0.82);
              cairo_rectangle (cr, lx, cy0, plot_w, cy1 - cy0);
              cairo_fill (cr);
            }
          else if (is_black_key (m))
            {
              c_mantle (cr, 0.35);
              cairo_rectangle (cr, lx, cy0, plot_w, cy1 - cy0);
              cairo_fill (cr);
            }

          /* Horizontal semitone hairline */
          if (((m % 12) + 12) % 12 == 0)
            c_surface1 (cr, 0.55);
          else
            c_surface0 (cr, 0.45);
          cairo_set_line_width (cr, 1.0);
          cairo_move_to (cr, lx, floor (y1) + 0.5);
          cairo_line_to (cr, width, floor (y1) + 0.5);
          cairo_stroke (cr);
        }
    }

  /* Vertical time grid lines (adaptive) */
  if (total_frames > 0 && sr > 0)
    {
      double total_sec = (double) total_frames / (double) sr;
      double step_sec = vt_pick_time_step (self, plot_w);
      double minor = step_sec / 5.0;
      if (step_sec <= 0.1)
        minor = step_sec / 2.0;
      double start_sec = self->view_start_norm * total_sec;
      double vis_sec = total_sec * self->view_span_norm;
      double first_m = floor (start_sec / minor) * minor;
      for (double t = first_m; t <= start_sec + vis_sec + minor; t += minor)
        {
          int64_t f = (int64_t) llround (t * (double) sr);
          double  x = frame_to_x (self, f, width);
          if (x < lx || x > width)
            continue;
          c_surface0 (cr, 0.22);
          cairo_set_line_width (cr, 1.0);
          cairo_move_to (cr, floor (x) + 0.5, VT_RULER_HEIGHT);
          cairo_line_to (cr, floor (x) + 0.5, height);
          cairo_stroke (cr);
        }
      double first_t = floor (start_sec / step_sec) * step_sec;
      for (double t = first_t; t <= start_sec + vis_sec + step_sec; t += step_sec)
        {
          int64_t f = (int64_t) llround (t * (double) sr);
          double  x = frame_to_x (self, f, width);
          if (x < lx || x > width)
            continue;
          c_surface0 (cr, 0.55);
          cairo_set_line_width (cr, 1.0);
          cairo_move_to (cr, floor (x) + 0.5, VT_RULER_HEIGHT);
          cairo_line_to (cr, floor (x) + 0.5, height);
          cairo_stroke (cr);
        }
    }

  /* Dim clip areas outside the region window */
  if (self->region && !self->show_full_clip)
    {
      int64_t ws = 0, we = 0;
      vt_get_region_window (self, &ws, &we);
      double xws = frame_to_x (self, ws, width);
      double xwe = frame_to_x (self, we, width);
      xws = CLAMP (xws, lx, (double) width);
      xwe = CLAMP (xwe, lx, (double) width);
      if (xws > lx)
        {
          c_crust (cr, 0.55);
          cairo_rectangle (cr, lx, VT_RULER_HEIGHT, xws - lx, plot_h);
          cairo_fill (cr);
        }
      if (xwe < (double) width)
        {
          c_crust (cr, 0.55);
          cairo_rectangle (cr, xwe, VT_RULER_HEIGHT, (double) width - xwe, plot_h);
          cairo_fill (cr);
        }
    }

  /* 2. Centered background audio waveform (#45475a Surface1; dual L/R in Time Only stereo) */
  if (total_frames > 0)
    {
      cairo_save (cr);
      cairo_rectangle (cr, lx, VT_RULER_HEIGHT, plot_w, plot_h);
      cairo_clip (cr);

      const float * ch0 = vocal_tune_get_source_channel (st, 0);
      const float * ch1 = (channels >= 2) ? vocal_tune_get_source_channel (st, 1) : NULL;
      const int     draw_lanes = (!is_pt && channels >= 2 && ch1) ? 2 : 1;

      for (int lane = 0; lane < draw_lanes; lane++)
        {
          const float * src = (lane == 0) ? ch0 : ch1;
          if (!src)
            continue;
          double lane_top = VT_RULER_HEIGHT + lane * (plot_h / draw_lanes);
          double lane_h = plot_h / draw_lanes;
          double mid_y = lane_top + lane_h * 0.5;
          double amp_h = lane_h * (is_pt ? 0.34 : 0.42);

          if (draw_lanes == 2 && lane == 1)
            {
              c_surface1 (cr, 0.45);
              cairo_set_line_width (cr, 1.0);
              cairo_move_to (cr, lx, floor (lane_top) + 0.5);
              cairo_line_to (cr, width, floor (lane_top) + 0.5);
              cairo_stroke (cr);
            }

          /* Subtle center axis */
          c_surface1 (cr, 0.30);
          cairo_set_line_width (cr, 1.0);
          cairo_move_to (cr, lx, floor (mid_y) + 0.5);
          cairo_line_to (cr, width, floor (mid_y) + 0.5);
          cairo_stroke (cr);

          c_surface1 (cr, is_pt ? 0.58 : 0.80);
          cairo_set_line_width (cr, 1.0);

          int px_count = (int) ceil (plot_w);
          for (int px = 0; px < px_count; px++)
            {
              int64_t t0 = x_to_frame (self, lx + px, width);
              int64_t t1 = x_to_frame (self, lx + px + 1, width);
              int64_t s0 = vocal_tune_target_to_source_frame (st, t0);
              int64_t s1 = vocal_tune_target_to_source_frame (st, t1);
              if (s1 < s0)
                {
                  int64_t tmp = s0;
                  s0 = s1;
                  s1 = tmp;
                }
              if (s0 >= (int64_t) total_frames)
                continue;
              if (s1 >= (int64_t) total_frames)
                s1 = (int64_t) total_frames - 1;
              if (s0 < 0)
                s0 = 0;

              int64_t step = MAX (1, (s1 - s0) / 32);
              float   mn = 0.0f, mx = 0.0f;
              for (int64_t k = s0; k <= s1; k += step)
                {
                  float v = src[k];
                  if (v < mn)
                    mn = v;
                  if (v > mx)
                    mx = v;
                }
              double x = lx + px + 0.5;
              double y_top = mid_y - mx * amp_h;
              double y_bot = mid_y - mn * amp_h;
              if (y_bot - y_top < 1.0)
                {
                  y_top = mid_y - 0.5;
                  y_bot = mid_y + 0.5;
                }
              cairo_move_to (cr, x, y_top);
              cairo_line_to (cr, x, y_bot);
            }
          cairo_stroke (cr);
        }

      /* 3. Sibilant / unvoiced diagonal hatch & Note Blobs & Dual Pitch Curves (Pitch & Time) */
      if (is_pt)
        {
          const size_t                   nf = vocal_tune_get_analysis_frame_count (st);
          const VocalTuneAnalysisFrame * frames = vocal_tune_get_analysis_frames (st);

          /* Sibilance Protect hatch overlay */
          if (vocal_tune_get_sibilance_protect (st) && frames && nf > 0)
            {
              size_t fi = 0;
              while (fi < nf)
                {
                  if (!frames[fi].sibilant)
                    {
                      fi++;
                      continue;
                    }
                  size_t s_start = fi;
                  while (fi < nf && frames[fi].sibilant)
                    fi++;
                  int64_t tf0 = vocal_tune_source_to_target_frame (
                    st, frames[s_start].center_frame);
                  int64_t tf1 = vocal_tune_source_to_target_frame (
                    st, frames[fi - 1].center_frame + vocal_tune_get_hop_size (st));
                  double x0 = frame_to_x (self, tf0, width);
                  double x1 = frame_to_x (self, tf1, width);
                  if (x1 >= lx && x0 <= width)
                    {
                      c_overlay0 (cr, 0.14);
                      cairo_rectangle (cr, x0, VT_RULER_HEIGHT, MAX (2.0, x1 - x0), plot_h);
                      cairo_fill (cr);
                      c_overlay0 (cr, 0.32);
                      cairo_set_line_width (cr, 1.0);
                      for (double hx = x0 - plot_h; hx < x1; hx += 10.0)
                        {
                          cairo_move_to (cr, hx, VT_RULER_HEIGHT + plot_h);
                          cairo_line_to (cr, hx + plot_h, VT_RULER_HEIGHT);
                        }
                      cairo_save (cr);
                      cairo_rectangle (cr, x0, VT_RULER_HEIGHT, MAX (2.0, x1 - x0), plot_h);
                      cairo_clip (cr);
                      cairo_stroke (cr);
                      cairo_restore (cr);
                    }
                }
            }

          /* Note blobs */
          const size_t          nn = vocal_tune_get_note_count (st);
          const VocalTuneNote * notes = vocal_tune_get_notes (st);
          const double          row_h = plot_h / self->view_midi_span;
          const double          blob_h = MIN (row_h, CLAMP (row_h * 0.84, 6.0, 22.0));

          for (size_t i = 0; i < nn; i++)
            {
              const VocalTuneNote * n = &notes[i];
              if (n->erased)
                continue;

              int64_t t0 = vocal_tune_source_to_target_frame (st, n->start_frame);
              int64_t t1 = vocal_tune_source_to_target_frame (st, n->end_frame);
              double  x0 = frame_to_x (self, t0, width);
              double  x1 = frame_to_x (self, t1, width);
              if (x1 < lx || x0 > width)
                continue;
              double bw = MAX (6.0, x1 - x0);
              double cy = midi_to_y (self, n->target_midi, height);
              double by = cy - blob_h * 0.5;

              /* Dotted boundary guides extending up to timeline ruler when selected */
              if (n->selected)
                {
                  double dashes[2] = { 3.0, 3.0 };
                  cairo_save (cr);
                  c_blue (cr, 0.55);
                  cairo_set_line_width (cr, 1.0);
                  cairo_set_dash (cr, dashes, 2, 0.0);
                  cairo_move_to (cr, floor (x0) + 0.5, VT_RULER_HEIGHT);
                  cairo_line_to (cr, floor (x0) + 0.5, by + blob_h);
                  cairo_move_to (cr, floor (x1) + 0.5, VT_RULER_HEIGHT);
                  cairo_line_to (cr, floor (x1) + 0.5, by + blob_h);
                  cairo_stroke (cr);
                  cairo_restore (cr);
                }

              /* Rounded note blob rectangle */
              double r = MIN (5.0, MIN (bw * 0.35, blob_h * 0.4));
              cairo_new_sub_path (cr);
              cairo_arc (cr, x0 + bw - r, by + r, r, -G_PI_2, 0.0);
              cairo_arc (cr, x0 + bw - r, by + blob_h - r, r, 0.0, G_PI_2);
              cairo_arc (cr, x0 + r, by + blob_h - r, r, G_PI_2, G_PI);
              cairo_arc (cr, x0 + r, by + r, r, G_PI, 1.5 * G_PI);
              cairo_close_path (cr);

              if (n->selected)
                {
                  c_blue (cr, 0.24);
                  cairo_fill_preserve (cr);
                  c_blue (cr, 0.95);
                  cairo_set_line_width (cr, 1.5);
                  cairo_stroke (cr);
                }
              else
                {
                  c_surface2 (cr, 0.36);
                  cairo_fill_preserve (cr);
                  c_surface2 (cr, 0.85);
                  cairo_set_line_width (cr, 1.0);
                  cairo_stroke (cr);
                }

              /* Crisp note name tag inside blob if wide enough */
              if (row_h >= 10.0 && bw >= 28.0)
                {
                  char nname[12];
                  vocal_tune_midi_to_name ((int) llround (n->target_midi), nname, sizeof (nname));
                  pango_layout_set_font_description (pl, n->selected ? fd_bold : fd_sm);
                  pango_layout_set_text (pl, nname, -1);
                  int tw = 0, th = 0;
                  pango_layout_get_pixel_size (pl, &tw, &th);
                  if (n->selected)
                    c_text (cr, 0.96);
                  else
                    c_subtext0 (cr, 0.90);
                  cairo_move_to (cr, x0 + 5.0, cy - th * 0.5);
                  pango_cairo_show_layout (cr, pl);
                }
            }

          /* Dual Pitch Curves: Original (#a6adc8 1.2px) + Live Corrected (#89b4fa 2.0px) */
          if (frames && nf > 1)
            {
              /* Original detected pitch trace */
              c_subtext0 (cr, 0.88);
              cairo_set_line_width (cr, 1.2);
              cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
              bool pen_down = false;
              for (size_t fi = 0; fi < nf; fi++)
                {
                  if (!frames[fi].voiced || frames[fi].orig_midi <= 0.0f)
                    {
                      pen_down = false;
                      continue;
                    }
                  int64_t tf = vocal_tune_source_to_target_frame (st, frames[fi].center_frame);
                  double  x = frame_to_x (self, tf, width);
                  double  y = midi_to_y (self, frames[fi].orig_midi, height);
                  if (x < lx - 4.0 || x > width + 4.0)
                    {
                      pen_down = false;
                      continue;
                    }
                  if (!pen_down)
                    {
                      cairo_move_to (cr, x, y);
                      pen_down = true;
                    }
                  else
                    {
                      cairo_line_to (cr, x, y);
                    }
                }
              cairo_stroke (cr);

              /* Live corrected pitch curve */
              c_blue (cr, 1.0);
              cairo_set_line_width (cr, 2.0);
              pen_down = false;
              for (size_t fi = 0; fi < nf; fi++)
                {
                  if (!frames[fi].voiced || frames[fi].corrected_midi <= 0.0f)
                    {
                      pen_down = false;
                      continue;
                    }
                  int64_t tf = vocal_tune_source_to_target_frame (st, frames[fi].center_frame);
                  double  x = frame_to_x (self, tf, width);
                  double  y = midi_to_y (self, frames[fi].corrected_midi, height);
                  if (x < lx - 4.0 || x > width + 4.0)
                    {
                      pen_down = false;
                      continue;
                    }
                  if (!pen_down)
                    {
                      cairo_move_to (cr, x, y);
                      pen_down = true;
                    }
                  else
                    {
                      cairo_line_to (cr, x, y);
                    }
                }
              cairo_stroke (cr);
            }
        }

      /* 4. Anchor / Stretch Points (BOTH Pitch & Time AND Time Only modes) */
      {
        const size_t            na = vocal_tune_get_anchor_count (st);
        const VocalTuneAnchor * anchors = vocal_tune_get_anchors (st);
        double                  dashes[2] = { 3.0, 3.0 };

        for (size_t i = 0; i < na; i++)
          {
            double x = frame_to_x (self, anchors[i].target_frame, width);
            if (x < lx - 20.0 || x > width + 20.0)
              continue;

            bool dragging_this =
              (self->drag_kind == VT_DRAG_ANCHOR && self->drag_anchor_idx == i);

            /* Vertical anchor line: dotted resting, solid #89b4fa while dragging */
            cairo_save (cr);
            if (dragging_this)
              {
                c_blue (cr, 1.0);
                cairo_set_line_width (cr, 1.8);
              }
            else
              {
                c_blue (cr, 0.78);
                cairo_set_line_width (cr, 1.2);
                cairo_set_dash (cr, dashes, 2, 0.0);
              }
            cairo_move_to (cr, floor (x) + 0.5, VT_RULER_HEIGHT + 7.0);
            cairo_line_to (cr, floor (x) + 0.5, height - 7.0);
            cairo_stroke (cr);
            cairo_restore (cr);

            /* Top downward triangle marker */
            c_blue (cr, dragging_this ? 1.0 : 0.92);
            cairo_move_to (cr, x, VT_RULER_HEIGHT + 8.0);
            cairo_line_to (cr, x - 5.5, VT_RULER_HEIGHT + 1.0);
            cairo_line_to (cr, x + 5.5, VT_RULER_HEIGHT + 1.0);
            cairo_close_path (cr);
            cairo_fill (cr);

            /* Bottom upward triangle marker */
            cairo_move_to (cr, x, height - 8.0);
            cairo_line_to (cr, x - 5.5, height - 1.0);
            cairo_line_to (cr, x + 5.5, height - 1.0);
            cairo_close_path (cr);
            cairo_fill (cr);

            /* Stretch-factor badge next to top marker (e.g. 1.00, 0.78, 1.25) */
            double ratio = vocal_tune_get_segment_stretch_ratio (st, (int) i);
            char   rbuf[16];
            snprintf (rbuf, sizeof (rbuf), "%.2f", ratio);
            pango_layout_set_font_description (pl, fd_bold);
            pango_layout_set_text (pl, rbuf, -1);
            int tw = 0, th = 0;
            pango_layout_get_pixel_size (pl, &tw, &th);

            c_mantle (cr, 0.90);
            cairo_rectangle (cr, x + 6.0, VT_RULER_HEIGHT + 2.0, tw + 6.0, th + 2.0);
            cairo_fill (cr);
            c_blue (cr, 0.65);
            cairo_set_line_width (cr, 0.8);
            cairo_rectangle (cr, x + 6.0, VT_RULER_HEIGHT + 2.0, tw + 6.0, th + 2.0);
            cairo_stroke (cr);

            if (fabs (ratio - 1.0) > 0.005)
              c_blue (cr, 1.0);
            else
              c_text (cr, 0.90);
            cairo_move_to (cr, x + 9.0, VT_RULER_HEIGHT + 3.0);
            pango_cairo_show_layout (cr, pl);
          }
      }

      /* 5. Drag-box selection rectangle */
      if (self->drag_kind == VT_DRAG_BOX_SELECT)
        {
          double rx = MIN (self->drag_start_x, self->drag_cur_x);
          double ry = MIN (self->drag_start_y, self->drag_cur_y);
          double rw = fabs (self->drag_cur_x - self->drag_start_x);
          double rh = fabs (self->drag_cur_y - self->drag_start_y);
          c_blue (cr, 0.14);
          cairo_rectangle (cr, rx, ry, rw, rh);
          cairo_fill_preserve (cr);
          c_blue (cr, 0.85);
          cairo_set_line_width (cr, 1.0);
          cairo_stroke (cr);
        }

      /* 6. Synchronized Playhead Line */
      if (PROJECT && TRANSPORT && PLAYHEAD)
        {
          signed_frame_t rel_local =
            (signed_frame_t) PLAYHEAD->frames - (signed_frame_t) self->region->base.pos.frames;
          signed_frame_t src_f =
            katnista_vocal_tune_region_local_to_source (self->region, rel_local);
          if (src_f >= 0 && src_f <= (signed_frame_t) total_frames)
            {
              double px = frame_to_x (self, (int64_t) src_f, width);
              if (px >= lx && px <= width)
                {
                  c_blue (cr, 0.95);
                  cairo_set_line_width (cr, 1.6);
                  cairo_move_to (cr, floor (px) + 0.5, VT_RULER_HEIGHT);
                  cairo_line_to (cr, floor (px) + 0.5, height);
                  cairo_stroke (cr);
                }
            }
        }

      cairo_restore (cr);
    }

  /* 7. Top Timeline Ruler */
  c_mantle (cr, 1.0);
  cairo_rectangle (cr, lx, 0, plot_w, VT_RULER_HEIGHT);
  cairo_fill (cr);
  c_crust (cr, 1.0);
  cairo_set_line_width (cr, 1.0);
  cairo_move_to (cr, 0, VT_RULER_HEIGHT - 0.5);
  cairo_line_to (cr, width, VT_RULER_HEIGHT - 0.5);
  cairo_stroke (cr);

  if (total_frames > 0 && sr > 0)
    {
      double total_sec = (double) total_frames / (double) sr;
      double step_sec = vt_pick_time_step (self, plot_w);
      double minor = step_sec / 5.0;
      if (step_sec <= 0.1)
        minor = step_sec / 2.0;
      double start_sec = self->view_start_norm * total_sec;
      double vis_sec = total_sec * self->view_span_norm;
      int max_labels = MAX (2, width / 64);
      int label_count = 0;

      double first_m = floor (start_sec / minor) * minor;
      for (double t = first_m; t <= start_sec + vis_sec + minor; t += minor)
        {
          int64_t f = (int64_t) llround (t * (double) sr);
          double  x = frame_to_x (self, f, width);
          if (x < lx || x > width)
            continue;
          c_surface1 (cr, 0.50);
          cairo_set_line_width (cr, 1.0);
          cairo_move_to (cr, floor (x) + 0.5, VT_RULER_HEIGHT - 3.0);
          cairo_line_to (cr, floor (x) + 0.5, VT_RULER_HEIGHT);
          cairo_stroke (cr);
        }

      double first_t = floor (start_sec / step_sec) * step_sec;
      pango_layout_set_font_description (pl, fd_sm);
      for (double t = first_t; t <= start_sec + vis_sec + step_sec && label_count < max_labels; t += step_sec)
        {
          int64_t f = (int64_t) llround (t * (double) sr);
          double  x = frame_to_x (self, f, width);
          if (x < lx || x > width - 10.0)
            continue;
          c_surface2 (cr, 0.85);
          cairo_set_line_width (cr, 1.0);
          cairo_move_to (cr, floor (x) + 0.5, VT_RULER_HEIGHT - 6.0);
          cairo_line_to (cr, floor (x) + 0.5, VT_RULER_HEIGHT);
          cairo_stroke (cr);

          char tbuf[24];
          vt_format_time_label (tbuf, sizeof (tbuf), t);
          pango_layout_set_text (pl, tbuf, -1);
          c_subtext0 (cr, 0.90);
          cairo_move_to (cr, x + 3.0, 4.0);
          pango_cairo_show_layout (cr, pl);
          label_count++;
        }
    }

  /* 8. Left Piano Keybed (Pitch & Time mode) */
  if (is_pt)
    {
      c_mantle (cr, 1.0);
      cairo_rectangle (cr, 0, 0, VT_KEYBED_WIDTH, height);
      cairo_fill (cr);

      /* Find selected note MIDI key for highlight */
      int                   sel_midi = -1;
      const size_t          nn = vocal_tune_get_note_count (st);
      const VocalTuneNote * notes = vocal_tune_get_notes (st);
      for (size_t i = 0; i < nn; i++)
        {
          if (notes[i].selected && !notes[i].erased)
            {
              sel_midi = (int) llround (notes[i].target_midi);
              break;
            }
        }

      int m_lo = (int) floor (self->view_top_midi - self->view_midi_span) - 1;
      int m_hi = (int) ceil (self->view_top_midi) + 1;

      cairo_save (cr);
      cairo_rectangle (cr, 0, VT_RULER_HEIGHT, VT_KEYBED_WIDTH, plot_h);
      cairo_clip (cr);

      for (int m = m_lo; m <= m_hi; m++)
        {
          double y0 = midi_to_y (self, (double) m + 0.5, height);
          double y1 = midi_to_y (self, (double) m - 0.5, height);
          double kh = y1 - y0;
          bool   blk = is_black_key (m);
          bool   is_sel = (m == sel_midi);

          if (is_sel)
            c_blue (cr, 1.0);
          else if (blk)
            c_crust (cr, 1.0);
          else
            c_surface0 (cr, 0.95);

          cairo_rectangle (cr, 1.0, y0 + 0.5, VT_KEYBED_WIDTH - 2.0, MAX (1.0, kh - 1.0));
          cairo_fill (cr);

          /* Highlight selected note key label OR octave C labels */
          if (is_sel || (((m % 12) + 12) % 12 == 0 && kh >= 9.0))
            {
              char nname[12];
              vocal_tune_midi_to_name (m, nname, sizeof (nname));
              pango_layout_set_font_description (pl, is_sel ? fd_bold : fd_sm);
              pango_layout_set_text (pl, nname, -1);
              int tw = 0, th = 0;
              pango_layout_get_pixel_size (pl, &tw, &th);
              if (is_sel)
                c_crust (cr, 1.0);
              else
                c_subtext0 (cr, 0.90);
              cairo_move_to (cr, VT_KEYBED_WIDTH - tw - 5.0, (y0 + y1 - th) * 0.5);
              pango_cairo_show_layout (cr, pl);
            }
        }
      cairo_restore (cr);

      /* Keybed right separator */
      c_crust (cr, 1.0);
      cairo_set_line_width (cr, 1.0);
      cairo_move_to (cr, VT_KEYBED_WIDTH - 0.5, 0);
      cairo_line_to (cr, VT_KEYBED_WIDTH - 0.5, height);
      cairo_stroke (cr);
    }

  pango_font_description_free (fd_sm);
  pango_font_description_free (fd_bold);
  g_object_unref (pl);
}

/* --- Overview Scrollpad Drawing --- */
static void
draw_overview_cb (
  GtkDrawingArea * area,
  cairo_t *        cr,
  int              width,
  int              height,
  gpointer         user_data)
{
  (void) area;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);

  c_crust (cr, 1.0);
  cairo_rectangle (cr, 0, 0, width, height);
  cairo_fill (cr);

  if (!self->region || !self->region->vocal_tune)
    return;

  KatnistaVocalTuneState * st = self->region->vocal_tune;
  const size_t             total = vocal_tune_get_source_frames (st);
  const float *            ch0 = vocal_tune_get_source_channel (st, 0);
  if (total == 0 || !ch0)
    return;

  double mid = height * 0.5;
  double amp = height * 0.42;
  c_surface2 (cr, 0.75);
  cairo_set_line_width (cr, 1.0);
  for (int px = 0; px < width; px++)
    {
      size_t s0 = (size_t) ((double) px / (double) MAX (1, width) * (double) total);
      size_t s1 = (size_t) ((double) (px + 1) / (double) MAX (1, width) * (double) total);
      if (s1 >= total)
        s1 = total - 1;
      size_t step = MAX (1, (s1 - s0) / 16);
      float  mx = 0.0f;
      for (size_t k = s0; k <= s1; k += step)
        {
          float a = fabsf (ch0[k]);
          if (a > mx)
            mx = a;
        }
      cairo_move_to (cr, px + 0.5, mid - mx * amp);
      cairo_line_to (cr, px + 0.5, mid + mx * amp);
    }
  cairo_stroke (cr);

  /* Draggable viewport rectangle */
  double vx = self->view_start_norm * width;
  double vw = MAX (10.0, self->view_span_norm * width);
  c_blue (cr, 0.18);
  cairo_rectangle (cr, vx, 1.0, vw, height - 2.0);
  cairo_fill_preserve (cr);
  c_blue (cr, 0.88);
  cairo_set_line_width (cr, 1.2);
  cairo_stroke (cr);
}

/* --- Hit-testing helpers --- */
static int
hit_test_anchor (VocalTuneWidget * self, double x, double canvas_w)
{
  if (!self->region || !self->region->vocal_tune)
    return -1;
  KatnistaVocalTuneState * st = self->region->vocal_tune;
  const size_t             na = vocal_tune_get_anchor_count (st);
  const VocalTuneAnchor *  anchors = vocal_tune_get_anchors (st);
  int                      best = -1;
  double                   best_d = 9.0;
  for (size_t i = 0; i < na; i++)
    {
      double ax = frame_to_x (self, anchors[i].target_frame, canvas_w);
      double d = fabs (x - ax);
      if (d < best_d)
        {
          best_d = d;
          best = (int) i;
        }
    }
  return best;
}

static int
hit_test_note (VocalTuneWidget * self, double x, double y, double w, double h)
{
  if (!self->region || !self->region->vocal_tune)
    return -1;
  KatnistaVocalTuneState * st = self->region->vocal_tune;
  if (vocal_tune_get_mode (st) != VOCAL_TUNE_MODE_PITCH_AND_TIME)
    return -1;
  const size_t          nn = vocal_tune_get_note_count (st);
  const VocalTuneNote * notes = vocal_tune_get_notes (st);
  const double          plot_h = MAX (1.0, h - VT_RULER_HEIGHT);
  const double          row_h = plot_h / self->view_midi_span;
  const double          blob_h = MIN (row_h, CLAMP (row_h * 0.84, 6.0, 22.0));

  for (size_t i = 0; i < nn; i++)
    {
      if (notes[i].erased)
        continue;
      int64_t t0 = vocal_tune_source_to_target_frame (st, notes[i].start_frame);
      int64_t t1 = vocal_tune_source_to_target_frame (st, notes[i].end_frame);
      double  x0 = frame_to_x (self, t0, w);
      double  x1 = frame_to_x (self, t1, w);
      double  cy = midi_to_y (self, notes[i].target_midi, h);
      if (x >= x0 - 2.0 && x <= x1 + 2.0 && fabs (y - cy) <= blob_h * 0.65)
        return (int) i;
    }
  return -1;
}

/* --- Canvas Pointer / Scroll Interactions --- */
static void
on_canvas_click_pressed (
  GtkGestureClick * gesture,
  int               n_press,
  double            x,
  double            y,
  gpointer          user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;

  KatnistaVocalTuneState * st = self->region->vocal_tune;
  double                   w = (double) gtk_widget_get_width (GTK_WIDGET (self->canvas));
  double                   h = (double) gtk_widget_get_height (GTK_WIDGET (self->canvas));
  double                   lx = canvas_left_x (self);
  if (x < lx)
    return;

  /* Click on timeline ruler -> move playhead */
  if (y < VT_RULER_HEIGHT)
    {
      if (PROJECT && TRANSPORT)
        {
          int64_t        src_f = x_to_frame (self, x, w);
          signed_frame_t local =
            katnista_vocal_tune_source_to_region_local (self->region, (signed_frame_t) src_f);
          signed_frame_t tl = (signed_frame_t) self->region->base.pos.frames + local;
          if (tl < 0)
            tl = 0;
          Position p;
          position_from_frames (&p, tl);
          transport_set_playhead_pos (TRANSPORT, &p);
          redraw_all (self);
        }
      return;
    }

  int hit_a = hit_test_anchor (self, x, w);
  int hit_n = hit_test_note (self, x, y, w, h);

  /* Double-click: delete existing anchor OR add new anchor (Manual p.46 & p.54) */
  if (n_press == 2)
    {
      if (hit_a >= 0)
        {
          vocal_tune_remove_anchor (st, (size_t) hit_a);
          trigger_async_render (self);
          vocal_tune_widget_refresh (self);
          return;
        }
      if (hit_n < 0 || vocal_tune_get_mode (st) == VOCAL_TUNE_MODE_TIME_ONLY)
        {
          int64_t tf = x_to_frame (self, x, w);
          vocal_tune_add_anchor_at_target (st, tf);
          trigger_async_render (self);
          vocal_tune_widget_refresh (self);
          return;
        }
    }

  /* Split Note tool: click inside note -> split & auto-return to Select (Manual p.12) */
  if (self->tool == VT_TOOL_SPLIT && hit_n >= 0)
    {
      int64_t tf = x_to_frame (self, x, w);
      if (vocal_tune_split_note (st, (size_t) hit_n, tf))
        {
          self->tool = VT_TOOL_SELECT;
          trigger_async_render (self);
          vocal_tune_widget_refresh (self);
        }
      return;
    }

  /* Erase Note tool: stays active until toggled off (Manual p.12) */
  if (self->tool == VT_TOOL_ERASE && hit_n >= 0)
    {
      if (vocal_tune_erase_note (st, (size_t) hit_n))
        {
          trigger_async_render (self);
          vocal_tune_widget_refresh (self);
        }
      return;
    }

  /* Normal Select tool click */
  GdkModifierType mods = gtk_event_controller_get_current_event_state (
    GTK_EVENT_CONTROLLER (gesture));
  bool additive = (mods & GDK_SHIFT_MASK) != 0;
  if (hit_n >= 0)
    {
      const VocalTuneNote * notes = vocal_tune_get_notes (st);
      if (!notes[hit_n].selected || additive)
        {
          vocal_tune_select_note (st, (size_t) hit_n, additive);
          vocal_tune_widget_refresh (self);
        }
    }
  else if (hit_a < 0 && !additive)
    {
      vocal_tune_select_all (st, false);
      vocal_tune_widget_refresh (self);
    }
}

static void
on_canvas_drag_begin (
  GtkGestureDrag * gesture,
  double           start_x,
  double           start_y,
  gpointer         user_data)
{
  (void) gesture;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  self->drag_kind = VT_DRAG_NONE;
  self->drag_undo_pushed = false;
  self->drag_last_semi_applied = 0.0;

  if (!self->region || !self->region->vocal_tune)
    return;
  if (self->tool != VT_TOOL_SELECT)
    return;

  double w = (double) gtk_widget_get_width (GTK_WIDGET (self->canvas));
  double h = (double) gtk_widget_get_height (GTK_WIDGET (self->canvas));
  if (start_x < canvas_left_x (self))
    return;

  self->drag_start_x = start_x;
  self->drag_start_y = start_y;
  self->drag_cur_x = start_x;
  self->drag_cur_y = start_y;

  if (start_y < VT_RULER_HEIGHT)
    {
      self->drag_kind = VT_DRAG_RULER;
      return;
    }

  int hit_a = hit_test_anchor (self, start_x, w);
  if (hit_a >= 0)
    {
      self->drag_kind = VT_DRAG_ANCHOR;
      self->drag_anchor_idx = (size_t) hit_a;
      return;
    }

  int hit_n = hit_test_note (self, start_x, start_y, w, h);
  if (hit_n >= 0)
    {
      self->drag_kind = VT_DRAG_NOTE_PITCH;
      return;
    }

  if (vocal_tune_get_mode (self->region->vocal_tune) == VOCAL_TUNE_MODE_PITCH_AND_TIME)
    {
      self->drag_kind = VT_DRAG_BOX_SELECT;
    }
}

static void
on_canvas_drag_update (
  GtkGestureDrag * gesture,
  double           offset_x,
  double           offset_y,
  gpointer         user_data)
{
  (void) gesture;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune || self->drag_kind == VT_DRAG_NONE)
    return;

  KatnistaVocalTuneState * st = self->region->vocal_tune;
  double                   w = (double) gtk_widget_get_width (GTK_WIDGET (self->canvas));
  double                   h = (double) gtk_widget_get_height (GTK_WIDGET (self->canvas));
  self->drag_cur_x = self->drag_start_x + offset_x;
  self->drag_cur_y = self->drag_start_y + offset_y;

  if (self->drag_kind == VT_DRAG_ANCHOR)
    {
      int64_t new_tf = x_to_frame (self, self->drag_cur_x, w);
      bool    rec = !self->drag_undo_pushed;
      if (vocal_tune_move_anchor (st, self->drag_anchor_idx, new_tf, rec))
        {
          if (rec)
            self->drag_undo_pushed = true;
          redraw_all (self);
        }
    }
  else if (self->drag_kind == VT_DRAG_NOTE_PITCH)
    {
      double plot_h = MAX (1.0, h - VT_RULER_HEIGHT);
      double total_semi = -(offset_y / plot_h) * self->view_midi_span;
      double step_semi =
        (vocal_tune_get_snap (st) == VT_SNAP_FREE) ? total_semi : round (total_semi);
      double delta = step_semi - self->drag_last_semi_applied;
      if (fabs (delta) >= 0.05)
        {
          bool rec = !self->drag_undo_pushed;
          vocal_tune_transpose_selected_notes (st, delta, rec);
          if (rec)
            self->drag_undo_pushed = true;
          self->drag_last_semi_applied = step_semi;
          redraw_all (self);
        }
    }
  else if (self->drag_kind == VT_DRAG_BOX_SELECT)
    {
      int64_t f0 = x_to_frame (self, self->drag_start_x, w);
      int64_t f1 = x_to_frame (self, self->drag_cur_x, w);
      double  m0 = y_to_midi (self, self->drag_start_y, h);
      double  m1 = y_to_midi (self, self->drag_cur_y, h);
      vocal_tune_select_notes_in_rect (st, f0, f1, m0, m1, false);
      redraw_all (self);
    }
  else if (self->drag_kind == VT_DRAG_RULER && PROJECT && TRANSPORT)
    {
      int64_t  rel_f = x_to_frame (self, self->drag_cur_x, w);
      Position p;
      position_from_frames (&p, (signed_frame_t) (self->region->base.pos.frames + rel_f));
      transport_set_playhead_pos (TRANSPORT, &p);
      redraw_all (self);
    }
}

static void
on_canvas_drag_end (
  GtkGestureDrag * gesture,
  double           offset_x,
  double           offset_y,
  gpointer         user_data)
{
  (void) gesture;
  (void) offset_x;
  (void) offset_y;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  VtDragKind        prev = self->drag_kind;
  self->drag_kind = VT_DRAG_NONE;
  if (prev == VT_DRAG_ANCHOR || prev == VT_DRAG_NOTE_PITCH)
    {
      trigger_async_render (self);
    }
  vocal_tune_widget_refresh (self);
}

static gboolean
on_canvas_scroll (
  GtkEventControllerScroll * ctrl,
  double                     dx,
  double                     dy,
  gpointer                   user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  GdkModifierType   mods =
    gtk_event_controller_get_current_event_state (GTK_EVENT_CONTROLLER (ctrl));
  bool is_ctrl = (mods & GDK_CONTROL_MASK) != 0;
  bool is_alt = (mods & GDK_ALT_MASK) != 0;
  bool is_shift = (mods & GDK_SHIFT_MASK) != 0;

  if (is_ctrl && is_shift)
    {
      /* Vertical zoom */
      double factor = (dy > 0) ? 1.15 : 0.87;
      double mid = self->view_top_midi - self->view_midi_span * 0.5;
      self->view_midi_span = CLAMP (self->view_midi_span * factor, 8.0, 48.0);
      self->view_top_midi = CLAMP (
        mid + self->view_midi_span * 0.5, VT_MIN_MIDI + self->view_midi_span, VT_MAX_MIDI);
    }
  else if (is_ctrl || is_alt)
    {
      /* Horizontal zoom centered */
      double factor = (dy > 0) ? 1.18 : 0.84;
      double center = self->view_start_norm + self->view_span_norm * 0.5;
      self->view_span_norm = CLAMP (self->view_span_norm * factor, vt_min_span_norm (self), 1.0);
      self->view_start_norm = CLAMP (
        center - self->view_span_norm * 0.5, 0.0, 1.0 - self->view_span_norm);
    }
  else if (is_shift || fabs (dx) > fabs (dy))
    {
      /* Horizontal scroll */
      double delta = ((fabs (dx) > 0.01) ? dx : dy) * self->view_span_norm * 0.12;
      self->view_start_norm =
        CLAMP (self->view_start_norm + delta, 0.0, 1.0 - self->view_span_norm);
    }
  else
    {
      /* Vertical scroll */
      self->view_top_midi = CLAMP (
        self->view_top_midi - dy * 1.5, VT_MIN_MIDI + self->view_midi_span, VT_MAX_MIDI);
    }
  redraw_all (self);
  return TRUE;
}

/* --- Overview Scrollpad Drag --- */
static void
on_overview_drag_begin (
  GtkGestureDrag * gesture,
  double           start_x,
  double           start_y,
  gpointer         user_data)
{
  (void) gesture;
  (void) start_y;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  double            w = MAX (1.0, (double) gtk_widget_get_width (GTK_WIDGET (self->overview)));
  double            norm = CLAMP (start_x / w, 0.0, 1.0);
  if (norm < self->view_start_norm || norm > self->view_start_norm + self->view_span_norm)
    {
      self->view_start_norm = CLAMP (
        norm - self->view_span_norm * 0.5, 0.0, 1.0 - self->view_span_norm);
      redraw_all (self);
    }
  self->drag_overview_start_norm = self->view_start_norm;
}

static void
on_overview_drag_update (
  GtkGestureDrag * gesture,
  double           offset_x,
  double           offset_y,
  gpointer         user_data)
{
  (void) gesture;
  (void) offset_y;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  double            w = MAX (1.0, (double) gtk_widget_get_width (GTK_WIDGET (self->overview)));
  self->view_start_norm = CLAMP (
    self->drag_overview_start_norm + offset_x / w, 0.0, 1.0 - self->view_span_norm);
  redraw_all (self);
}

/* --- Slider Row Construction (Double-click resets; Click value to type exact) --- */
static void
apply_slider_value (VtSliderRow * row, double val, bool record_undo)
{
  VocalTuneWidget * self = row->owner;
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  KatnistaVocalTuneState * st = self->region->vocal_tune;
  val = CLAMP (val, row->min_val, row->max_val);

  if (row->field_id == -1)
    {
      vocal_tune_set_note_sensitivity (st, (int) llround (val));
    }
  else if (
    row->field_id == VT_PARAM_VOLUME_DB
    && vocal_tune_get_mode (st) == VOCAL_TUNE_MODE_TIME_ONLY)
    {
      if (record_undo)
        vocal_tune_push_undo_snapshot (st);
      vocal_tune_set_global_volume_db (st, (float) val);
    }
  else
    {
      vocal_tune_set_param_field (
        st, (VocalTuneParamField) row->field_id, (float) val, record_undo);
    }

  char buf[32];
  if (row->decimals == 0)
    snprintf (buf, sizeof (buf), "%.0f%s", val, row->unit);
  else
    snprintf (buf, sizeof (buf), "%.*f%s", row->decimals, val, row->unit);
  gtk_button_set_label (GTK_BUTTON (row->val_btn), buf);

  trigger_async_render (self);
}

static void
on_slider_value_changed (GtkRange * range, gpointer user_data)
{
  VtSliderRow * row = (VtSliderRow *) user_data;
  if (row->owner->syncing_ui)
    return;
  apply_slider_value (row, gtk_range_get_value (range), false);
}

static void
on_slider_click_pressed (
  GtkGestureClick * gesture,
  int               n_press,
  double            x,
  double            y,
  gpointer          user_data)
{
  (void) gesture;
  (void) x;
  (void) y;
  VtSliderRow * row = (VtSliderRow *) user_data;
  if (!row->owner->region || !row->owner->region->vocal_tune)
    return;

  if (n_press == 2)
    {
      /* Double-click resets slider to default value */
      apply_slider_value (row, row->def_val, true);
      row->owner->syncing_ui = true;
      gtk_range_set_value (GTK_RANGE (row->scale), row->def_val);
      row->owner->syncing_ui = false;
      vocal_tune_widget_refresh (row->owner);
    }
  else if (n_press == 1)
    {
      /* Push one undo snapshot at drag start */
      if (row->field_id != -1)
        vocal_tune_push_undo_snapshot (row->owner->region->vocal_tune);
    }
}

static void
on_val_btn_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VtSliderRow * row = (VtSliderRow *) user_data;
  char          buf[32];
  snprintf (buf, sizeof (buf), "%.*f", row->decimals, gtk_range_get_value (GTK_RANGE (row->scale)));
  gtk_editable_set_text (GTK_EDITABLE (row->val_entry), buf);
  gtk_stack_set_visible_child_name (row->val_stack, "entry");
  gtk_widget_grab_focus (row->val_entry);
}

static void
on_val_entry_activate (GtkEntry * entry, gpointer user_data)
{
  VtSliderRow * row = (VtSliderRow *) user_data;
  const char *  txt = gtk_editable_get_text (GTK_EDITABLE (entry));
  char *        endp = NULL;
  double        v = g_ascii_strtod (txt, &endp);
  if (endp != txt)
    {
      apply_slider_value (row, v, true);
      row->owner->syncing_ui = true;
      gtk_range_set_value (GTK_RANGE (row->scale), CLAMP (v, row->min_val, row->max_val));
      row->owner->syncing_ui = false;
    }
  gtk_stack_set_visible_child_name (row->val_stack, "btn");
  vocal_tune_widget_refresh (row->owner);
}

static void
build_slider_row (
  VocalTuneWidget * self,
  VtSliderRow *     row,
  GtkWidget *       parent,
  const char *      title,
  double            min_v,
  double            max_v,
  double            def_v,
  double            step,
  int               decimals,
  const char *      unit,
  int               field_id)
{
  row->owner = self;
  row->min_val = min_v;
  row->max_val = max_v;
  row->def_val = def_v;
  row->step = step;
  row->decimals = decimals;
  row->unit = unit;
  row->field_id = field_id;

  /* One-column row: label on the left, full-width slider, value on the right. */
  row->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (row->box, "vt-param-row");
  gtk_widget_add_css_class (row->box, "vt-param-tile");

  row->label = gtk_label_new (title);
  gtk_label_set_xalign (GTK_LABEL (row->label), 0.0f);
  gtk_widget_set_valign (row->label, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (row->label, "vt-param-label");
  gtk_box_append (GTK_BOX (row->box), row->label);

  GtkAdjustment * adj = gtk_adjustment_new (def_v, min_v, max_v, step, step * 5.0, 0.0);
  row->scale = GTK_SCALE (gtk_scale_new (GTK_ORIENTATION_HORIZONTAL, adj));
  gtk_scale_set_draw_value (row->scale, FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (row->scale), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (row->scale), GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (GTK_WIDGET (row->scale), "vt-param-scale");
  g_signal_connect (row->scale, "value-changed", G_CALLBACK (on_slider_value_changed), row);

  GtkGesture * click = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click), GDK_BUTTON_PRIMARY);
  g_signal_connect (click, "pressed", G_CALLBACK (on_slider_click_pressed), row);
  gtk_widget_add_controller (GTK_WIDGET (row->scale), GTK_EVENT_CONTROLLER (click));

  gtk_box_append (GTK_BOX (row->box), GTK_WIDGET (row->scale));

  row->val_stack = GTK_STACK (gtk_stack_new ());
  gtk_widget_set_size_request (GTK_WIDGET (row->val_stack), 62, -1);
  gtk_widget_set_hexpand (GTK_WIDGET (row->val_stack), FALSE);
  gtk_widget_set_hexpand_set (GTK_WIDGET (row->val_stack), TRUE);

  row->val_btn = gtk_button_new_with_label ("0");
  gtk_widget_add_css_class (row->val_btn, "vt-val-btn");
  gtk_widget_set_tooltip_text (row->val_btn, "Click to type exact value");
  g_signal_connect (row->val_btn, "clicked", G_CALLBACK (on_val_btn_clicked), row);

  row->val_entry = gtk_entry_new ();
  gtk_widget_add_css_class (row->val_entry, "vt-val-entry");
  gtk_entry_set_max_length (GTK_ENTRY (row->val_entry), 10);
  gtk_editable_set_width_chars (GTK_EDITABLE (row->val_entry), 5);
  gtk_editable_set_max_width_chars (GTK_EDITABLE (row->val_entry), 6);
  g_signal_connect (row->val_entry, "activate", G_CALLBACK (on_val_entry_activate), row);

  gtk_stack_add_named (row->val_stack, row->val_btn, "btn");
  gtk_stack_add_named (row->val_stack, row->val_entry, "entry");
  gtk_stack_set_visible_child_name (row->val_stack, "btn");
  gtk_box_append (GTK_BOX (row->box), GTK_WIDGET (row->val_stack));

  if (GTK_IS_FLOW_BOX (parent))
    gtk_flow_box_append (GTK_FLOW_BOX (parent), row->box);
  else
    gtk_box_append (GTK_BOX (parent), row->box);
}

/* --- Control Callbacks --- */
static void
on_active_toggled (GtkToggleButton * btn, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  vocal_tune_set_active (self->region->vocal_tune, gtk_toggle_button_get_active (btn));
  redraw_all (self);
}

static void
on_mode_toggled (GtkToggleButton * btn, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  if (!gtk_toggle_button_get_active (btn))
    return;
  VocalTuneMode m = (btn == self->mode_to_btn)
                      ? VOCAL_TUNE_MODE_TIME_ONLY
                      : VOCAL_TUNE_MODE_PITCH_AND_TIME;
  vocal_tune_set_mode (self->region->vocal_tune, m);
  trigger_async_render (self);
  vocal_tune_widget_refresh (self);
}

static void
on_undo_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;
  if (vocal_tune_undo (self->region->vocal_tune))
    {
      trigger_async_render (self);
      vocal_tune_widget_refresh (self);
    }
}

static void
on_redo_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;
  if (vocal_tune_redo (self->region->vocal_tune))
    {
      trigger_async_render (self);
      vocal_tune_widget_refresh (self);
    }
}

static void
on_tool_toggled (GtkToggleButton * btn, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !gtk_toggle_button_get_active (btn))
    return;
  if (btn == self->tool_split_btn)
    self->tool = VT_TOOL_SPLIT;
  else if (btn == self->tool_erase_btn)
    self->tool = VT_TOOL_ERASE;
  else
    self->tool = VT_TOOL_SELECT;
}

static void
on_select_all_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;
  vocal_tune_select_all (self->region->vocal_tune, true);
  vocal_tune_widget_refresh (self);
}

static void
on_key_changed (GObject * obj, GParamSpec * pspec, gpointer user_data)
{
  (void) pspec;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  guint sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  vocal_tune_set_key (self->region->vocal_tune, (int) sel);
  trigger_async_render (self);
  vocal_tune_widget_refresh (self);
}

static void
on_scale_changed (GObject * obj, GParamSpec * pspec, gpointer user_data)
{
  (void) pspec;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  guint          sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  VocalTuneScale sc = (VocalTuneScale) sel;
  vocal_tune_set_scale (self->region->vocal_tune, sc);
  if (sc == VT_SCALE_SYNC_CHORD_TRACK)
    katnista_vocal_tune_sync_chord_track (self->region);
  trigger_async_render (self);
  vocal_tune_widget_refresh (self);
}

static void
on_snap_changed (GObject * obj, GParamSpec * pspec, gpointer user_data)
{
  (void) pspec;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  guint sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  vocal_tune_set_snap (self->region->vocal_tune, (VocalTuneSnap) sel);
}

static void
on_detect_key_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;
  vocal_tune_push_undo_snapshot (self->region->vocal_tune);
  vocal_tune_detect_key_scale (self->region->vocal_tune);
  trigger_async_render (self);
  vocal_tune_widget_refresh (self);
}

static void
on_engine_toggled (GtkToggleButton * btn, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  if (!gtk_toggle_button_get_active (btn))
    return;
  VocalTuneEngine eng = (btn == self->eng_psola_btn)
                          ? VOCAL_TUNE_ENGINE_PSOLA
                          : VOCAL_TUNE_ENGINE_R3_FINER;
  vocal_tune_set_engine (self->region->vocal_tune, eng);
  trigger_async_render (self);
}

static void
on_sibilance_toggled (GtkToggleButton * btn, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  vocal_tune_set_sibilance_protect (
    self->region->vocal_tune, gtk_toggle_button_get_active (btn));
  trigger_async_render (self);
}

static void
on_preset_selected (GObject * obj, GParamSpec * pspec, gpointer user_data)
{
  (void) pspec;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui || !self->region || !self->region->vocal_tune)
    return;
  guint idx = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  if (idx < self->num_presets)
    {
      vocal_tune_apply_preset (self->region->vocal_tune, &self->presets[idx]);
      snprintf (
        self->prefs.last_preset_name, sizeof (self->prefs.last_preset_name),
        "%s", self->presets[idx].name);
      save_user_prefs (self);
      trigger_async_render (self);
      vocal_tune_widget_refresh (self);
    }
}

static void
on_save_preset_response (AdwMessageDialog * dlg, const char * resp, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  GtkEntry *        entry = g_object_get_data (G_OBJECT (dlg), "preset-entry");
  if (strcmp (resp, "save") == 0 && entry && self->region && self->region->vocal_tune)
    {
      const char * nm = gtk_editable_get_text (GTK_EDITABLE (entry));
      if (nm && nm[0] != '\0')
        {
          VocalTuneNoteParams p = vocal_tune_get_active_params (self->region->vocal_tune, NULL);
          size_t              new_cnt = self->num_presets + 1;
          VocalTunePreset *   arr = g_new0 (VocalTunePreset, new_cnt);
          memcpy (arr, self->presets, self->num_presets * sizeof (VocalTunePreset));
          snprintf (arr[self->num_presets].name, sizeof (arr[self->num_presets].name), "%s", nm);
          arr[self->num_presets].is_factory = false;
          arr[self->num_presets].params = p;
          vocal_tune_presets_free (self->presets);
          /* Re-save via prefs API then reload so ownership stays consistent */
          snprintf (self->prefs.last_preset_name, sizeof (self->prefs.last_preset_name), "%s", nm);
          char * path = vocal_tune_default_presets_path ();
          vocal_tune_prefs_save (path, &self->prefs, arr, new_cnt);
          g_free (arr);
          vocal_tune_prefs_load (path, &self->prefs, &self->presets, &self->num_presets);
          g_free (path);
          self->syncing_ui = true;
          rebuild_preset_dropdown (self);
          gtk_drop_down_set_selected (self->preset_dd, (guint) (self->num_presets - 1));
          self->syncing_ui = false;
        }
    }
}

static void
on_save_preset_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  GtkWindow *       parent = GTK_WINDOW (gtk_widget_get_root (GTK_WIDGET (self)));
  AdwMessageDialog * dlg = ADW_MESSAGE_DIALOG (adw_message_dialog_new (
    parent, "Save Vocal Tune Preset", "Enter a name for the current settings:"));
  GtkWidget * entry = gtk_entry_new ();
  gtk_editable_set_text (GTK_EDITABLE (entry), "Custom Vocal");
  adw_message_dialog_set_extra_child (dlg, entry);
  g_object_set_data (G_OBJECT (dlg), "preset-entry", entry);
  adw_message_dialog_add_responses (dlg, "cancel", "Cancel", "save", "Save", NULL);
  adw_message_dialog_set_response_appearance (dlg, "save", ADW_RESPONSE_SUGGESTED);
  g_signal_connect (dlg, "response", G_CALLBACK (on_save_preset_response), self);
  gtk_window_present (GTK_WINDOW (dlg));
}

static void
on_del_preset_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  guint             idx = gtk_drop_down_get_selected (self->preset_dd);
  if (idx >= self->num_presets || self->presets[idx].is_factory)
    return;
  size_t            new_cnt = self->num_presets - 1;
  VocalTunePreset * arr = g_new0 (VocalTunePreset, MAX (1, new_cnt));
  size_t            j = 0;
  for (size_t i = 0; i < self->num_presets; i++)
    {
      if (i != idx)
        arr[j++] = self->presets[i];
    }
  char * path = vocal_tune_default_presets_path ();
  vocal_tune_prefs_save (path, &self->prefs, arr, new_cnt);
  g_free (arr);
  vocal_tune_presets_free (self->presets);
  vocal_tune_prefs_load (path, &self->prefs, &self->presets, &self->num_presets);
  g_free (path);
  self->syncing_ui = true;
  rebuild_preset_dropdown (self);
  gtk_drop_down_set_selected (self->preset_dd, 0);
  self->syncing_ui = false;
}

static void
on_reset_confirm_response (AdwMessageDialog * dlg, const char * resp, gpointer user_data)
{
  (void) dlg;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (strcmp (resp, "reset") == 0 && self->region && self->region->vocal_tune)
    {
      vocal_tune_reset_note_data (self->region->vocal_tune);
      trigger_async_render (self);
      vocal_tune_widget_refresh (self);
    }
}

static void
on_reset_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget *  self = Z_VOCAL_TUNE_WIDGET (user_data);
  GtkWindow *        parent = GTK_WINDOW (gtk_widget_get_root (GTK_WIDGET (self)));
  AdwMessageDialog * dlg = ADW_MESSAGE_DIALOG (adw_message_dialog_new (
    parent, "Reset Note Data?",
    "This removes all pitch edits, note splits, erasures, and anchors and clears the Undo stack."));
  adw_message_dialog_add_responses (dlg, "cancel", "Cancel", "reset", "Reset", NULL);
  adw_message_dialog_set_response_appearance (dlg, "reset", ADW_RESPONSE_DESTRUCTIVE);
  g_signal_connect (dlg, "response", G_CALLBACK (on_reset_confirm_response), self);
  gtk_window_present (GTK_WINDOW (dlg));
}

static void
on_remove_confirm_response (AdwMessageDialog * dlg, const char * resp, gpointer user_data)
{
  (void) dlg;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (strcmp (resp, "remove") == 0 && self->region)
    {
      katnista_vocal_tune_remove_from_region (self->region);
      self->region = NULL;
      if (self->is_popout && g_popout_win)
        gtk_window_close (g_popout_win);
      else if (self->close_cb)
        self->close_cb (self->close_cb_data);
    }
}

static void
on_remove_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget *  self = Z_VOCAL_TUNE_WIDGET (user_data);
  GtkWindow *        parent = GTK_WINDOW (gtk_widget_get_root (GTK_WIDGET (self)));
  AdwMessageDialog * dlg = ADW_MESSAGE_DIALOG (adw_message_dialog_new (
    parent, "Remove Correction?",
    "Completely remove Katnista Vocal Tune processing from this clip? Original audio remains untouched."));
  adw_message_dialog_add_responses (dlg, "cancel", "Cancel", "remove", "Remove", NULL);
  adw_message_dialog_set_response_appearance (dlg, "remove", ADW_RESPONSE_DESTRUCTIVE);
  g_signal_connect (dlg, "response", G_CALLBACK (on_remove_confirm_response), self);
  gtk_window_present (GTK_WINDOW (dlg));
}

static void
on_clear_anchors_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;
  vocal_tune_clear_anchors (self->region->vocal_tune);
  trigger_async_render (self);
  vocal_tune_widget_refresh (self);
}

static void
on_export_midi_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;
  GError * err = NULL;
  if (!katnista_vocal_tune_export_as_midi (self->region, &err))
    {
      g_warning ("Export as MIDI failed: %s", err ? err->message : "unknown");
      g_clear_error (&err);
    }
}

static void
on_commit_clip_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region || !self->region->vocal_tune)
    return;
  GError * err = NULL;
  if (katnista_vocal_tune_commit_to_clip (self->region, &err))
    {
      self->region = NULL;
      if (self->is_popout && g_popout_win)
        gtk_window_close (g_popout_win);
      else if (self->close_cb)
        self->close_cb (self->close_cb_data);
    }
  else
    {
      g_warning ("Commit to Clip failed: %s", err ? err->message : "unknown");
      g_clear_error (&err);
    }
}

static void
on_pref_toggled (GtkToggleButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui)
    return;
  self->prefs.estimate_key_scale = gtk_toggle_button_get_active (self->pref_est_key_btn);
  self->prefs.start_without_correction = gtk_toggle_button_get_active (self->pref_no_corr_btn);
  self->prefs.start_with_last_preset = gtk_toggle_button_get_active (self->pref_last_preset_btn);
  self->prefs.follow_playhead = gtk_toggle_button_get_active (self->pref_follow_btn);
  save_user_prefs (self);
}

static void
on_auto_anchors_changed (GObject * obj, GParamSpec * pspec, gpointer user_data)
{
  (void) pspec;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui)
    return;
  VocalTuneAutoAnchors aa =
    (VocalTuneAutoAnchors) gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  self->prefs.auto_anchors = aa;
  if (self->region && self->region->vocal_tune)
    vocal_tune_set_auto_anchors (self->region->vocal_tune, aa);
  save_user_prefs (self);
}

static void
on_waveform_mode_toggled (GtkToggleButton * btn, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui)
    return;
  if (!gtk_toggle_button_get_active (btn))
    return;
  if (self->is_popout)
    return;
  if (self->show_waveform_cb)
    self->show_waveform_cb (self->show_waveform_cb_data);
}

static void
on_popout_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!self->region)
    return;
  VocalTuneMode m = self->region->vocal_tune
                      ? vocal_tune_get_mode (self->region->vocal_tune)
                      : VOCAL_TUNE_MODE_PITCH_AND_TIME;
  GtkWindow *   parent = GTK_WINDOW (gtk_widget_get_root (GTK_WIDGET (self)));
  vocal_tune_open_popout_window (self->region, m, false, parent);
}

static void
on_close_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->is_popout && g_popout_win)
    gtk_window_close (g_popout_win);
  else if (self->close_cb)
    self->close_cb (self->close_cb_data);
}

static void
on_play_start_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!PROJECT || !TRANSPORT || !self->region)
    return;
  transport_set_playhead_pos (TRANSPORT, &self->region->base.pos);
  transport_request_roll (TRANSPORT, true);
}

static void
on_play_cursor_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  (void) user_data;
  if (!PROJECT || !TRANSPORT)
    return;
  if (TRANSPORT_IS_ROLLING)
    transport_request_pause (TRANSPORT, true);
  else
    transport_request_roll (TRANSPORT, true);
}

static void
on_stop_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (!PROJECT || !TRANSPORT)
    return;
  transport_request_pause (TRANSPORT, true);
  if (self->region)
    transport_set_playhead_pos (TRANSPORT, &self->region->base.pos);
  redraw_all (self);
}

static void
on_zoom_h_in_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  double            center = self->view_start_norm + self->view_span_norm * 0.5;
  self->view_span_norm = CLAMP (self->view_span_norm * 0.72, vt_min_span_norm (self), 1.0);
  self->view_start_norm = CLAMP (
    center - self->view_span_norm * 0.5, 0.0, 1.0 - self->view_span_norm);
  redraw_all (self);
}

static void
on_zoom_h_out_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  double            center = self->view_start_norm + self->view_span_norm * 0.5;
  self->view_span_norm = CLAMP (self->view_span_norm * 1.38, vt_min_span_norm (self), 1.0);
  self->view_start_norm = CLAMP (
    center - self->view_span_norm * 0.5, 0.0, 1.0 - self->view_span_norm);
  redraw_all (self);
}

static void
on_zoom_v_in_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  double            mid = self->view_top_midi - self->view_midi_span * 0.5;
  self->view_midi_span = CLAMP (self->view_midi_span * 0.80, 8.0, 48.0);
  self->view_top_midi = CLAMP (
    mid + self->view_midi_span * 0.5, VT_MIN_MIDI + self->view_midi_span, VT_MAX_MIDI);
  redraw_all (self);
}

static void
on_zoom_v_out_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  double            mid = self->view_top_midi - self->view_midi_span * 0.5;
  self->view_midi_span = CLAMP (self->view_midi_span * 1.25, 8.0, 48.0);
  self->view_top_midi = CLAMP (
    mid + self->view_midi_span * 0.5, VT_MIN_MIDI + self->view_midi_span, VT_MAX_MIDI);
  redraw_all (self);
}

static void
on_scope_toggled (GtkToggleButton * btn, gpointer user_data)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (user_data);
  if (self->syncing_ui)
    return;
  if (!gtk_toggle_button_get_active (btn))
    return;
  self->show_full_clip = (btn == self->scope_full_btn);
  self->syncing_ui = true;
  gtk_toggle_button_set_active (self->scope_region_btn, !self->show_full_clip);
  gtk_toggle_button_set_active (self->scope_full_btn, self->show_full_clip);
  self->syncing_ui = false;
  vt_fit_scope (self);
  vt_fit_pitch_axis (self, -1);
  redraw_all (self);
}

static void
on_fit_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  fit_view_to_clip (Z_VOCAL_TUNE_WIDGET (user_data));
}

static void
tick_ctx_free (gpointer data)
{
  GWeakRef * wref = data;
  g_weak_ref_clear (wref);
  g_free (wref);
}

static gboolean
on_tick_timer (gpointer user_data)
{
  GWeakRef * wref = user_data;
  VocalTuneWidget * self = g_weak_ref_get (wref);
  if (!self)
    return G_SOURCE_REMOVE;

  /* ZRYTHM, PROJECT and TRANSPORT disappear during shutdown, while this
   * timer can still be dispatched. Stop touching them as soon as the project
   * is gone, and keep the widget alive only for this callback. */
  if (
    !ZRYTHM || !ZRYTHM->project || !ZRYTHM->project->audio_engine
    || !ZRYTHM->project->audio_engine->transport)
    {
      g_object_unref (self);
      return G_SOURCE_CONTINUE;
    }
  if (!gtk_widget_get_visible (GTK_WIDGET (self)))
    {
      g_object_unref (self);
      return G_SOURCE_CONTINUE;
    }

  uint32_t sr = (AUDIO_ENGINE && AUDIO_ENGINE->sample_rate > 0)
                  ? (uint32_t) AUDIO_ENGINE->sample_rate
                  : 48000u;
  double   secs = (double) PLAYHEAD->frames / (double) sr;
  if (secs < 0.0)
    secs = 0.0;
  int mins = (int) (secs / 60.0);
  int sec = (int) secs % 60;
  int ms = (int) ((secs - floor (secs)) * 1000.0);
  char tbuf[32];
  snprintf (tbuf, sizeof (tbuf), "%02d:%02d:%03d", mins, sec, ms);
  gtk_label_set_text (self->time_label, tbuf);

  int bars = position_get_bars (PLAYHEAD, true);
  int beats = position_get_beats (PLAYHEAD, true);
  int ticks = (int) position_get_ticks (PLAYHEAD);
  char bbuf[32];
  snprintf (bbuf, sizeof (bbuf), "%02d:%02d:%03d", bars, beats, ticks);
  gtk_label_set_text (self->bbt_label, bbuf);

  if (self->play_cursor_btn)
    {
      const bool rolling = TRANSPORT_IS_ROLLING;
      if (rolling != self->play_icon_rolling)
        {
          self->play_icon_rolling = rolling;
          gtk_button_set_icon_name (
            self->play_cursor_btn,
            rolling ? "media-playback-pause-symbolic"
                    : "media-playback-start-symbolic");
        }
    }

  if (TRANSPORT_IS_ROLLING && self->region && self->region->vocal_tune)
    {
      if (self->prefs.follow_playhead)
        {
          size_t total = vocal_tune_get_source_frames (self->region->vocal_tune);
          if (total > 0)
            {
              signed_frame_t rel_local =
                (signed_frame_t) PLAYHEAD->frames - (signed_frame_t) self->region->base.pos.frames;
              signed_frame_t src_f =
                katnista_vocal_tune_region_local_to_source (self->region, rel_local);
              double norm = (double) src_f / (double) total;
              if (norm >= 0.0 && norm <= 1.0)
                {
                  if (norm < self->view_start_norm || norm > self->view_start_norm + self->view_span_norm)
                    {
                      self->view_start_norm = CLAMP (
                        norm - self->view_span_norm * 0.2, 0.0, 1.0 - self->view_span_norm);
                    }
                }
            }
        }
      redraw_all (self);
    }

  g_object_unref (self);
  return G_SOURCE_CONTINUE;
}

static GtkWidget *
make_sep (void)
{
  GtkWidget * sep = gtk_separator_new (GTK_ORIENTATION_VERTICAL);
  gtk_widget_add_css_class (sep, "vt-toolbar-sep");
  return sep;
}

static GtkWidget *
make_icon_button (const char * icon_name, const char * tooltip)
{
  GtkWidget * btn = gtk_button_new_from_icon_name (icon_name);
  gtk_widget_add_css_class (btn, "vt-btn");
  gtk_widget_add_css_class (btn, "vt-icon-btn");
  gtk_widget_set_tooltip_text (btn, tooltip);
  return btn;
}

static GtkWidget *
make_top_bar_scroll (GtkWidget * row)
{
  GtkWidget * sw = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (
    GTK_SCROLLED_WINDOW (sw), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_propagate_natural_width (
    GTK_SCROLLED_WINDOW (sw), FALSE);
  gtk_scrolled_window_set_propagate_natural_height (
    GTK_SCROLLED_WINDOW (sw), TRUE);
  gtk_scrolled_window_set_has_frame (GTK_SCROLLED_WINDOW (sw), FALSE);
  gtk_scrolled_window_set_overlay_scrolling (GTK_SCROLLED_WINDOW (sw), TRUE);
  gtk_widget_set_hexpand (sw, TRUE);
  gtk_widget_set_vexpand (sw, FALSE);
  gtk_widget_add_css_class (sw, "vt-bar-scroll");
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (sw), row);
  return sw;
}

static GtkWidget *
make_section_header (const char * title)
{
  GtkWidget * lbl = gtk_label_new (title);
  gtk_label_set_xalign (GTK_LABEL (lbl), 0.0f);
  gtk_widget_add_css_class (lbl, "vt-section-hdr");
  return lbl;
}

static void
on_clip_action_clicked (GtkButton * btn, gpointer user_data)
{
  (void) btn;
  if (user_data)
    gtk_popover_popdown (GTK_POPOVER (user_data));
}

static void
vocal_tune_widget_dispose (GObject * obj)
{
  VocalTuneWidget * self = Z_VOCAL_TUNE_WIDGET (obj);
  if (self->tick_timer_id > 0)
    {
      g_source_remove (self->tick_timer_id);
      self->tick_timer_id = 0;
    }
  if (self->presets)
    {
      vocal_tune_presets_free (self->presets);
      self->presets = NULL;
      self->num_presets = 0;
    }
  G_OBJECT_CLASS (vocal_tune_widget_parent_class)->dispose (obj);
}

static void
vocal_tune_widget_init (VocalTuneWidget * self)
{
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self), GTK_ORIENTATION_VERTICAL);
  gtk_box_set_spacing (GTK_BOX (self), 0);
  gtk_widget_add_css_class (GTK_WIDGET (self), "vocal-tune-root");
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);

  self->view_start_norm = 0.0;
  self->view_span_norm = 1.0;
  self->view_top_midi = 74.0;
  self->view_midi_span = 22.0;
  self->tool = VT_TOOL_SELECT;

  /* Load user preferences & presets */
  char * prefs_path = vocal_tune_default_presets_path ();
  vocal_tune_prefs_load (prefs_path, &self->prefs, &self->presets, &self->num_presets);
  g_free (prefs_path);

  /* =========================================================================
   * TOP BAR — ROW 1: Tools, Scale, Mode & Engine (ZERO overflow menus!)
   * ========================================================================= */
  GtkWidget * row1 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class (row1, "vt-top-bar");
  gtk_widget_add_css_class (row1, "vt-top-bar-row1");

  /* Embedded mode switcher: Wave | Vocal Tune (hidden in pop-out window) */
  {
    GtkWidget * view_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (view_grp, "linked");
    gtk_widget_add_css_class (view_grp, "vt-linked");
    GtkToggleButton * wave_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Wave"));
    GtkToggleButton * vt_mode_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Vocal Tune"));
    gtk_toggle_button_set_group (vt_mode_btn, wave_btn);
    gtk_toggle_button_set_active (vt_mode_btn, TRUE);
    gtk_widget_add_css_class (GTK_WIDGET (wave_btn), "vt-btn");
    gtk_widget_add_css_class (GTK_WIDGET (vt_mode_btn), "vt-btn");
    g_signal_connect (wave_btn, "toggled", G_CALLBACK (on_waveform_mode_toggled), self);
    gtk_box_append (GTK_BOX (view_grp), GTK_WIDGET (wave_btn));
    gtk_box_append (GTK_BOX (view_grp), GTK_WIDGET (vt_mode_btn));
    self->view_mode_grp = view_grp;
    gtk_box_append (GTK_BOX (row1), view_grp);
    self->view_mode_sep = make_sep ();
    gtk_box_append (GTK_BOX (row1), self->view_mode_sep);
  }

  self->active_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("On"));
  gtk_widget_add_css_class (GTK_WIDGET (self->active_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->active_btn), "vt-power-btn");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->active_btn), "Active / Bypass Vocal Tune");
  g_signal_connect (self->active_btn, "toggled", G_CALLBACK (on_active_toggled), self);
  gtk_box_append (GTK_BOX (row1), GTK_WIDGET (self->active_btn));

  /* Mode segmented toggle */
  GtkWidget * mode_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (mode_grp, "linked");
  gtk_widget_add_css_class (mode_grp, "vt-linked");
  self->mode_pt_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Pitch & Time"));
  self->mode_to_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Time Only"));
  gtk_toggle_button_set_group (self->mode_to_btn, self->mode_pt_btn);
  gtk_widget_add_css_class (GTK_WIDGET (self->mode_pt_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->mode_to_btn), "vt-btn");
  g_signal_connect (self->mode_pt_btn, "toggled", G_CALLBACK (on_mode_toggled), self);
  g_signal_connect (self->mode_to_btn, "toggled", G_CALLBACK (on_mode_toggled), self);
  gtk_box_append (GTK_BOX (mode_grp), GTK_WIDGET (self->mode_pt_btn));
  gtk_box_append (GTK_BOX (mode_grp), GTK_WIDGET (self->mode_to_btn));
  gtk_box_append (GTK_BOX (row1), mode_grp);

  gtk_box_append (GTK_BOX (row1), make_sep ());

  /* Undo / Redo */
  GtkWidget * undo_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  self->undo_btn = GTK_BUTTON (make_icon_button ("edit-undo-symbolic", "Undo"));
  self->redo_btn = GTK_BUTTON (make_icon_button ("edit-redo-symbolic", "Redo"));
  g_signal_connect (self->undo_btn, "clicked", G_CALLBACK (on_undo_clicked), self);
  g_signal_connect (self->redo_btn, "clicked", G_CALLBACK (on_redo_clicked), self);
  gtk_box_append (GTK_BOX (undo_grp), GTK_WIDGET (self->undo_btn));
  gtk_box_append (GTK_BOX (undo_grp), GTK_WIDGET (self->redo_btn));
  gtk_box_append (GTK_BOX (row1), undo_grp);

  gtk_box_append (GTK_BOX (row1), make_sep ());

  /* Tool mode toggle: Select | Split | Erase */
  GtkWidget * tool_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (tool_grp, "linked");
  gtk_widget_add_css_class (tool_grp, "vt-linked");
  self->tool_select_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Select"));
  self->tool_split_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Split"));
  self->tool_erase_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Erase"));
  gtk_toggle_button_set_group (self->tool_split_btn, self->tool_select_btn);
  gtk_toggle_button_set_group (self->tool_erase_btn, self->tool_select_btn);
  gtk_toggle_button_set_active (self->tool_select_btn, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (self->tool_select_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->tool_split_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->tool_erase_btn), "vt-btn");
  g_signal_connect (self->tool_select_btn, "toggled", G_CALLBACK (on_tool_toggled), self);
  g_signal_connect (self->tool_split_btn, "toggled", G_CALLBACK (on_tool_toggled), self);
  g_signal_connect (self->tool_erase_btn, "toggled", G_CALLBACK (on_tool_toggled), self);
  gtk_box_append (GTK_BOX (tool_grp), GTK_WIDGET (self->tool_select_btn));
  gtk_box_append (GTK_BOX (tool_grp), GTK_WIDGET (self->tool_split_btn));
  gtk_box_append (GTK_BOX (tool_grp), GTK_WIDGET (self->tool_erase_btn));
  gtk_box_append (GTK_BOX (row1), tool_grp);

  self->select_all_btn = GTK_BUTTON (gtk_button_new_with_label ("All"));
  gtk_widget_add_css_class (GTK_WIDGET (self->select_all_btn), "vt-btn");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->select_all_btn), "Select All Notes");
  g_signal_connect (self->select_all_btn, "clicked", G_CALLBACK (on_select_all_clicked), self);
  gtk_box_append (GTK_BOX (row1), GTK_WIDGET (self->select_all_btn));

  GtkWidget * spacer1 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (spacer1, TRUE);
  gtk_box_append (GTK_BOX (row1), spacer1);

  /* Engine: R3 Finer | PSOLA + Sibilance Protect */
  GtkWidget * eng_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (eng_grp, "linked");
  gtk_widget_add_css_class (eng_grp, "vt-linked");
  self->eng_r3_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("R3 Finer"));
  self->eng_psola_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("PSOLA"));
  gtk_toggle_button_set_group (self->eng_psola_btn, self->eng_r3_btn);
  gtk_widget_add_css_class (GTK_WIDGET (self->eng_r3_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->eng_psola_btn), "vt-btn");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->eng_r3_btn), "Pitch Engine: R3 Finer");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->eng_psola_btn), "Pitch Engine: PSOLA");
  g_signal_connect (self->eng_r3_btn, "toggled", G_CALLBACK (on_engine_toggled), self);
  g_signal_connect (self->eng_psola_btn, "toggled", G_CALLBACK (on_engine_toggled), self);
  gtk_box_append (GTK_BOX (eng_grp), GTK_WIDGET (self->eng_r3_btn));
  gtk_box_append (GTK_BOX (eng_grp), GTK_WIDGET (self->eng_psola_btn));
  gtk_box_append (GTK_BOX (row1), eng_grp);

  self->sibilance_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Sibilance"));
  gtk_widget_add_css_class (GTK_WIDGET (self->sibilance_btn), "vt-btn");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->sibilance_btn), "Sibilance Protect");
  g_signal_connect (self->sibilance_btn, "toggled", G_CALLBACK (on_sibilance_toggled), self);
  gtk_box_append (GTK_BOX (row1), GTK_WIDGET (self->sibilance_btn));

  gtk_box_append (GTK_BOX (row1), make_sep ());

  self->popout_btn = GTK_BUTTON (gtk_button_new_with_label ("Pop Out"));
  gtk_widget_add_css_class (GTK_WIDGET (self->popout_btn), "vt-btn");
  g_signal_connect (self->popout_btn, "clicked", G_CALLBACK (on_popout_clicked), self);
  gtk_box_append (GTK_BOX (row1), GTK_WIDGET (self->popout_btn));

  self->close_btn =
    GTK_BUTTON (make_icon_button ("window-close-symbolic", "Close Vocal Tune"));
  gtk_widget_add_css_class (GTK_WIDGET (self->close_btn), "vt-close-btn");
  g_signal_connect (self->close_btn, "clicked", G_CALLBACK (on_close_clicked), self);
  gtk_box_append (GTK_BOX (row1), GTK_WIDGET (self->close_btn));

  gtk_box_append (GTK_BOX (self), make_top_bar_scroll (row1));

  /* =========================================================================
   * TOP BAR — ROW 2: Presets | Key, Scale & Snap | Clip & Settings Menus
   * ========================================================================= */
  GtkWidget * row2 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class (row2, "vt-top-bar");
  gtk_widget_add_css_class (row2, "vt-top-bar-row2");

  GtkWidget * preset_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  self->preset_dd = GTK_DROP_DOWN (gtk_drop_down_new (NULL, NULL));
  rebuild_preset_dropdown (self);
  gtk_widget_add_css_class (GTK_WIDGET (self->preset_dd), "vt-dropdown");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->preset_dd), "Vocal Tune Presets");
  g_signal_connect (self->preset_dd, "notify::selected", G_CALLBACK (on_preset_selected), self);
  gtk_box_append (GTK_BOX (preset_grp), GTK_WIDGET (self->preset_dd));

  self->save_preset_btn = GTK_BUTTON (
    make_icon_button ("document-save-symbolic", "Save Preset"));
  self->del_preset_btn = GTK_BUTTON (
    make_icon_button ("user-trash-symbolic", "Delete Preset"));
  g_signal_connect (self->save_preset_btn, "clicked", G_CALLBACK (on_save_preset_clicked), self);
  g_signal_connect (self->del_preset_btn, "clicked", G_CALLBACK (on_del_preset_clicked), self);
  gtk_box_append (GTK_BOX (preset_grp), GTK_WIDGET (self->save_preset_btn));
  gtk_box_append (GTK_BOX (preset_grp), GTK_WIDGET (self->del_preset_btn));
  gtk_box_append (GTK_BOX (row2), preset_grp);

  gtk_box_append (GTK_BOX (row2), make_sep ());

  /* Key, Scale, Snap To, Detect Key */
  const char * const key_items[] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B", NULL
  };
  self->key_dd = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (key_items));
  gtk_widget_add_css_class (GTK_WIDGET (self->key_dd), "vt-dropdown");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->key_dd), "Musical Key");
  g_signal_connect (self->key_dd, "notify::selected", G_CALLBACK (on_key_changed), self);
  gtk_box_append (GTK_BOX (row2), GTK_WIDGET (self->key_dd));

  const char * const scale_items[] = {
    "Chromatic", "Major", "Minor", "Harmonic Minor", "Melodic Minor",
    "Pentatonic", "Blues", "Sync Chord Track", NULL
  };
  self->scale_dd = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (scale_items));
  gtk_widget_add_css_class (GTK_WIDGET (self->scale_dd), "vt-dropdown");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->scale_dd), "Scale");
  g_signal_connect (self->scale_dd, "notify::selected", G_CALLBACK (on_scale_changed), self);
  gtk_box_append (GTK_BOX (row2), GTK_WIDGET (self->scale_dd));

  const char * const snap_items[] = { "Snap: Scale", "Snap: Chrom", "Snap: Free", NULL };
  self->snap_dd = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (snap_items));
  gtk_widget_add_css_class (GTK_WIDGET (self->snap_dd), "vt-dropdown");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->snap_dd), "Snap Mode");
  g_signal_connect (self->snap_dd, "notify::selected", G_CALLBACK (on_snap_changed), self);
  gtk_box_append (GTK_BOX (row2), GTK_WIDGET (self->snap_dd));

  self->detect_key_btn = GTK_BUTTON (gtk_button_new_with_label ("Detect Key"));
  gtk_widget_add_css_class (GTK_WIDGET (self->detect_key_btn), "vt-btn");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->detect_key_btn), "Detect Key and Scale from Audio");
  g_signal_connect (self->detect_key_btn, "clicked", G_CALLBACK (on_detect_key_clicked), self);
  gtk_box_append (GTK_BOX (row2), GTK_WIDGET (self->detect_key_btn));

  GtkWidget * spacer2 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (spacer2, TRUE);
  gtk_box_append (GTK_BOX (row2), spacer2);

  /* Clip Actions popover */
  GtkWidget * clip_mb = gtk_menu_button_new ();
  gtk_menu_button_set_label (GTK_MENU_BUTTON (clip_mb), "Clip");
  gtk_menu_button_set_always_show_arrow (GTK_MENU_BUTTON (clip_mb), TRUE);
  gtk_widget_add_css_class (clip_mb, "vt-menubtn");
  gtk_widget_set_tooltip_text (clip_mb, "Clip Actions");
  GtkWidget * clip_pop = gtk_popover_new ();
  GtkWidget * clip_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class (clip_box, "vt-menu-box");

  self->reset_btn = GTK_BUTTON (gtk_button_new_with_label ("Reset Notes"));
  self->remove_btn = GTK_BUTTON (gtk_button_new_with_label ("Remove"));
  self->clear_anchors_btn = GTK_BUTTON (gtk_button_new_with_label ("Clear Anchors"));
  self->export_midi_btn = GTK_BUTTON (gtk_button_new_with_label ("Export MIDI"));
  self->commit_clip_btn = GTK_BUTTON (gtk_button_new_with_label ("Commit Clip"));
  gtk_widget_add_css_class (GTK_WIDGET (self->reset_btn), "vt-menu-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->remove_btn), "vt-menu-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->clear_anchors_btn), "vt-menu-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->export_midi_btn), "vt-menu-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->commit_clip_btn), "vt-menu-btn");
  g_signal_connect (self->reset_btn, "clicked", G_CALLBACK (on_reset_clicked), self);
  g_signal_connect (self->remove_btn, "clicked", G_CALLBACK (on_remove_clicked), self);
  g_signal_connect (self->clear_anchors_btn, "clicked", G_CALLBACK (on_clear_anchors_clicked), self);
  g_signal_connect (self->export_midi_btn, "clicked", G_CALLBACK (on_export_midi_clicked), self);
  g_signal_connect (self->commit_clip_btn, "clicked", G_CALLBACK (on_commit_clip_clicked), self);
  g_signal_connect_after (self->reset_btn, "clicked", G_CALLBACK (on_clip_action_clicked), clip_pop);
  g_signal_connect_after (self->remove_btn, "clicked", G_CALLBACK (on_clip_action_clicked), clip_pop);
  g_signal_connect_after (self->clear_anchors_btn, "clicked", G_CALLBACK (on_clip_action_clicked), clip_pop);
  g_signal_connect_after (self->export_midi_btn, "clicked", G_CALLBACK (on_clip_action_clicked), clip_pop);
  g_signal_connect_after (self->commit_clip_btn, "clicked", G_CALLBACK (on_clip_action_clicked), clip_pop);
  gtk_box_append (GTK_BOX (clip_box), GTK_WIDGET (self->reset_btn));
  gtk_box_append (GTK_BOX (clip_box), GTK_WIDGET (self->remove_btn));
  gtk_box_append (GTK_BOX (clip_box), GTK_WIDGET (self->clear_anchors_btn));
  gtk_box_append (GTK_BOX (clip_box), GTK_WIDGET (self->export_midi_btn));
  gtk_box_append (GTK_BOX (clip_box), GTK_WIDGET (self->commit_clip_btn));
  gtk_popover_set_child (GTK_POPOVER (clip_pop), clip_box);
  gtk_menu_button_set_popover (GTK_MENU_BUTTON (clip_mb), clip_pop);
  gtk_box_append (GTK_BOX (row2), clip_mb);

  /* Vocal Tune Settings popover (Manual p.14-15 preferences) */
  GtkWidget * settings_mb = gtk_menu_button_new ();
  gtk_menu_button_set_label (GTK_MENU_BUTTON (settings_mb), "Settings");
  gtk_menu_button_set_always_show_arrow (GTK_MENU_BUTTON (settings_mb), TRUE);
  gtk_widget_add_css_class (settings_mb, "vt-menubtn");
  gtk_widget_set_tooltip_text (settings_mb, "Vocal Tune Defaults & Behavior");
  GtkWidget * settings_pop = gtk_popover_new ();
  GtkWidget * settings_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_add_css_class (settings_box, "vt-menu-box");
  gtk_widget_add_css_class (settings_box, "vt-settings-box");

  GtkWidget * prefs_hdr = gtk_label_new ("DEFAULTS");
  gtk_label_set_xalign (GTK_LABEL (prefs_hdr), 0.0f);
  gtk_widget_add_css_class (prefs_hdr, "vt-popover-hdr");
  gtk_box_append (GTK_BOX (settings_box), prefs_hdr);

  self->pref_est_key_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Estimate Key & Scale"));
  self->pref_no_corr_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Start Without Correction"));
  self->pref_last_preset_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Start With Last Preset"));
  self->pref_follow_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Follow Playhead"));
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->pref_est_key_btn), "Estimate Key/Scale on open");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->pref_no_corr_btn), "Start Without Correction");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->pref_last_preset_btn), "Start With Last Preset");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->pref_follow_btn), "Follow Playhead");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_est_key_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_no_corr_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_last_preset_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_follow_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_est_key_btn), "vt-popover-toggle");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_no_corr_btn), "vt-popover-toggle");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_last_preset_btn), "vt-popover-toggle");
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_follow_btn), "vt-popover-toggle");
  g_signal_connect (self->pref_est_key_btn, "toggled", G_CALLBACK (on_pref_toggled), self);
  g_signal_connect (self->pref_no_corr_btn, "toggled", G_CALLBACK (on_pref_toggled), self);
  g_signal_connect (self->pref_last_preset_btn, "toggled", G_CALLBACK (on_pref_toggled), self);
  g_signal_connect (self->pref_follow_btn, "toggled", G_CALLBACK (on_pref_toggled), self);
  gtk_box_append (GTK_BOX (settings_box), GTK_WIDGET (self->pref_est_key_btn));
  gtk_box_append (GTK_BOX (settings_box), GTK_WIDGET (self->pref_no_corr_btn));
  gtk_box_append (GTK_BOX (settings_box), GTK_WIDGET (self->pref_last_preset_btn));
  gtk_box_append (GTK_BOX (settings_box), GTK_WIDGET (self->pref_follow_btn));

  GtkWidget * pop_sep = gtk_separator_new (GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_add_css_class (pop_sep, "vt-popover-sep");
  gtk_box_append (GTK_BOX (settings_box), pop_sep);

  GtkWidget * aa_hdr = gtk_label_new ("AUTO-ANCHORS");
  gtk_label_set_xalign (GTK_LABEL (aa_hdr), 0.0f);
  gtk_widget_add_css_class (aa_hdr, "vt-popover-hdr");
  gtk_box_append (GTK_BOX (settings_box), aa_hdr);

  const char * const aa_items[] = {
    "Anchors: None", "Anchors: Single", "Anchors: Group", NULL
  };
  self->pref_auto_anchors_dd = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (aa_items));
  gtk_widget_add_css_class (GTK_WIDGET (self->pref_auto_anchors_dd), "vt-dropdown");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->pref_auto_anchors_dd), "Auto-Anchors Mode");
  g_signal_connect (
    self->pref_auto_anchors_dd, "notify::selected", G_CALLBACK (on_auto_anchors_changed), self);
  gtk_box_append (GTK_BOX (settings_box), GTK_WIDGET (self->pref_auto_anchors_dd));

  gtk_popover_set_child (GTK_POPOVER (settings_pop), settings_box);
  gtk_menu_button_set_popover (GTK_MENU_BUTTON (settings_mb), settings_pop);
  gtk_box_append (GTK_BOX (row2), settings_mb);

  gtk_box_append (GTK_BOX (self), make_top_bar_scroll (row2));

  /* =========================================================================
   * CENTER WORKSPACE: Interactive Pitch/Time Canvas + Compact Parameter Dock
   * ========================================================================= */
  GtkWidget * center_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (center_box, TRUE);
  gtk_widget_set_vexpand (center_box, TRUE);

  self->canvas = GTK_DRAWING_AREA (gtk_drawing_area_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (self->canvas), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self->canvas), TRUE);
  /* Canvas plot height (minus 24 px ruler) must stay >= 150 px. */
  gtk_widget_set_size_request (GTK_WIDGET (self->canvas), 180, 170);
  gtk_drawing_area_set_draw_func (self->canvas, draw_canvas_cb, self, NULL);

  GtkGesture * click_ctrl = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click_ctrl), GDK_BUTTON_PRIMARY);
  g_signal_connect (click_ctrl, "pressed", G_CALLBACK (on_canvas_click_pressed), self);
  gtk_widget_add_controller (GTK_WIDGET (self->canvas), GTK_EVENT_CONTROLLER (click_ctrl));

  GtkGesture * drag_ctrl = gtk_gesture_drag_new ();
  g_signal_connect (drag_ctrl, "drag-begin", G_CALLBACK (on_canvas_drag_begin), self);
  g_signal_connect (drag_ctrl, "drag-update", G_CALLBACK (on_canvas_drag_update), self);
  g_signal_connect (drag_ctrl, "drag-end", G_CALLBACK (on_canvas_drag_end), self);
  gtk_widget_add_controller (GTK_WIDGET (self->canvas), GTK_EVENT_CONTROLLER (drag_ctrl));

  GtkEventController * scroll_ctrl =
    gtk_event_controller_scroll_new (GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
  g_signal_connect (scroll_ctrl, "scroll", G_CALLBACK (on_canvas_scroll), self);
  gtk_widget_add_controller (GTK_WIDGET (self->canvas), scroll_ctrl);

  gtk_box_append (GTK_BOX (center_box), GTK_WIDGET (self->canvas));

  /* Right Compact Parameter Inspector (All 11 Sliders Directly Visible) */
  GtkWidget * insp_scroll = gtk_scrolled_window_new ();
  self->insp_scroll = GTK_SCROLLED_WINDOW (insp_scroll);
  gtk_scrolled_window_set_policy (
    self->insp_scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_width (self->insp_scroll, FALSE);
  gtk_scrolled_window_set_propagate_natural_height (self->insp_scroll, TRUE);
  gtk_scrolled_window_set_min_content_height (self->insp_scroll, 150);
  gtk_widget_set_hexpand (insp_scroll, FALSE);
  gtk_widget_set_hexpand_set (insp_scroll, TRUE);
  gtk_widget_set_size_request (insp_scroll, 360, -1);
  gtk_widget_add_css_class (insp_scroll, "vt-inspector");

  GtkWidget * insp_vbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (insp_vbox, "vt-inspector-inner");

  /* PITCH */
  self->inspector_pitch_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->inspector_pitch_box, "vt-insp-card");
  build_slider_row (self, &self->sliders[0], self->inspector_pitch_box, "Note Sensitivity", 0, 100, 60, 1, 0, "", -1);
  build_slider_row (self, &self->sliders[1], self->inspector_pitch_box, "Retune Time", 0, 500, 70, 1, 0, " ms", VT_PARAM_RETUNE_TIME);
  build_slider_row (self, &self->sliders[2], self->inspector_pitch_box, "Retune Amount", 0, 100, 80, 1, 0, "%", VT_PARAM_RETUNE_AMOUNT);
  build_slider_row (self, &self->sliders[3], self->inspector_pitch_box, "Pitch Quantize", 0, 100, 100, 1, 0, "%", VT_PARAM_PITCH_QUANTIZATION);

  /* TONE */
  self->inspector_tone_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->inspector_tone_box, "vt-insp-card");
  build_slider_row (self, &self->sliders[4], self->inspector_tone_box, "Volume", -40, 12, 0, 0.5, 1, " dB", VT_PARAM_VOLUME_DB);
  build_slider_row (self, &self->sliders[5], self->inspector_tone_box, "Formant Corr.", 0, 100, 100, 1, 0, "%", VT_PARAM_FORMANT_CORRECTION);
  build_slider_row (self, &self->sliders[6], self->inspector_tone_box, "Formant Shift", -12, 12, 0, 0.1, 1, " st", VT_PARAM_FORMANT_SHIFT);

  /* VIBRATO */
  self->inspector_vib_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->inspector_vib_box, "vt-insp-card");
  build_slider_row (self, &self->sliders[7], self->inspector_vib_box, "Vibrato Depth", 0, 100, 0, 1, 0, "%", VT_PARAM_VIBRATO_DEPTH);
  build_slider_row (self, &self->sliders[8], self->inspector_vib_box, "Vibrato Rate", 2.0, 8.0, 5.0, 0.1, 1, " Hz", VT_PARAM_VIBRATO_RATE);
  build_slider_row (self, &self->sliders[9], self->inspector_vib_box, "Pre Delay", 0, 2000, 500, 10, 0, " ms", VT_PARAM_VIBRATO_PRE_DELAY);
  build_slider_row (self, &self->sliders[10], self->inspector_vib_box, "Rate Delay", 0, 2000, 1000, 10, 0, " ms", VT_PARAM_VIBRATO_RATE_DELAY);

  gtk_box_append (GTK_BOX (insp_vbox), make_section_header ("PITCH"));
  gtk_box_append (GTK_BOX (insp_vbox), self->inspector_pitch_box);
  gtk_box_append (GTK_BOX (insp_vbox), make_section_header ("TONE"));
  gtk_box_append (GTK_BOX (insp_vbox), self->inspector_tone_box);
  gtk_box_append (GTK_BOX (insp_vbox), make_section_header ("VIBRATO"));
  gtk_box_append (GTK_BOX (insp_vbox), self->inspector_vib_box);

  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (insp_scroll), insp_vbox);
  gtk_box_append (GTK_BOX (center_box), insp_scroll);

  gtk_box_append (GTK_BOX (self), center_box);

  /* =========================================================================
   * BOTTOM MINI-BAR & CLIP OVERVIEW SCROLLPAD
   * ========================================================================= */
  GtkWidget * bot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (bot, "vt-bottom-bar");

  self->play_start_btn = GTK_BUTTON (
    make_icon_button ("media-skip-backward-symbolic", "Play from Start"));
  self->play_cursor_btn = GTK_BUTTON (
    make_icon_button ("media-playback-start-symbolic", "Play / Pause"));
  self->stop_btn = GTK_BUTTON (
    make_icon_button ("media-playback-stop-symbolic", "Stop"));
  gtk_widget_add_css_class (GTK_WIDGET (self->play_start_btn), "vt-transport-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->play_cursor_btn), "vt-transport-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->stop_btn), "vt-transport-btn");
  g_signal_connect (self->play_start_btn, "clicked", G_CALLBACK (on_play_start_clicked), self);
  g_signal_connect (self->play_cursor_btn, "clicked", G_CALLBACK (on_play_cursor_clicked), self);
  g_signal_connect (self->stop_btn, "clicked", G_CALLBACK (on_stop_clicked), self);
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (self->play_start_btn));
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (self->play_cursor_btn));
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (self->stop_btn));

  self->time_label = GTK_LABEL (gtk_label_new ("00:00:000"));
  self->bbt_label = GTK_LABEL (gtk_label_new ("01:01:000"));
  gtk_widget_add_css_class (GTK_WIDGET (self->time_label), "vt-time-readout");
  gtk_widget_add_css_class (GTK_WIDGET (self->bbt_label), "vt-time-readout");
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (self->time_label));
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (self->bbt_label));

  self->overview = GTK_DRAWING_AREA (gtk_drawing_area_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (self->overview), TRUE);
  gtk_widget_set_size_request (GTK_WIDGET (self->overview), 80, 18);
  gtk_widget_add_css_class (GTK_WIDGET (self->overview), "vt-overview");
  gtk_drawing_area_set_draw_func (self->overview, draw_overview_cb, self, NULL);
  GtkGesture * ov_drag = gtk_gesture_drag_new ();
  g_signal_connect (ov_drag, "drag-begin", G_CALLBACK (on_overview_drag_begin), self);
  g_signal_connect (ov_drag, "drag-update", G_CALLBACK (on_overview_drag_update), self);
  gtk_widget_add_controller (GTK_WIDGET (self->overview), GTK_EVENT_CONTROLLER (ov_drag));
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (self->overview));

  /* Scope toggle: Region | Full File */
  GtkWidget * scope_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (scope_grp, "linked");
  gtk_widget_add_css_class (scope_grp, "vt-linked");
  self->scope_region_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Region"));
  self->scope_full_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label ("Full File"));
  gtk_widget_add_css_class (GTK_WIDGET (self->scope_region_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->scope_full_btn), "vt-btn");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->scope_region_btn), "Show Selected Region");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->scope_full_btn), "Show Full Audio File");
  gtk_toggle_button_set_active (self->scope_region_btn, TRUE);
  gtk_toggle_button_set_active (self->scope_full_btn, FALSE);
  g_signal_connect (self->scope_region_btn, "toggled", G_CALLBACK (on_scope_toggled), self);
  g_signal_connect (self->scope_full_btn, "toggled", G_CALLBACK (on_scope_toggled), self);
  gtk_box_append (GTK_BOX (scope_grp), GTK_WIDGET (self->scope_region_btn));
  gtk_box_append (GTK_BOX (scope_grp), GTK_WIDGET (self->scope_full_btn));
  gtk_box_append (GTK_BOX (bot), scope_grp);
  gtk_box_append (GTK_BOX (bot), make_sep ());

  self->zoom_h_out_btn = GTK_BUTTON (gtk_button_new_with_label ("H-"));
  self->zoom_h_in_btn = GTK_BUTTON (gtk_button_new_with_label ("H+"));
  self->zoom_v_out_btn = GTK_BUTTON (gtk_button_new_with_label ("V-"));
  self->zoom_v_in_btn = GTK_BUTTON (gtk_button_new_with_label ("V+"));
  self->fit_btn = GTK_BUTTON (gtk_button_new_with_label ("Fit"));
  gtk_widget_add_css_class (GTK_WIDGET (self->zoom_h_out_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->zoom_h_in_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->zoom_v_out_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->zoom_v_in_btn), "vt-btn");
  gtk_widget_add_css_class (GTK_WIDGET (self->fit_btn), "vt-btn");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->zoom_h_out_btn), "Zoom Out (Time)");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->zoom_h_in_btn), "Zoom In (Time)");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->zoom_v_out_btn), "Zoom Out (Pitch)");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->zoom_v_in_btn), "Zoom In (Pitch)");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->fit_btn), "Fit View to Selection");
  g_signal_connect (self->zoom_h_out_btn, "clicked", G_CALLBACK (on_zoom_h_out_clicked), self);
  g_signal_connect (self->zoom_h_in_btn, "clicked", G_CALLBACK (on_zoom_h_in_clicked), self);
  g_signal_connect (self->zoom_v_out_btn, "clicked", G_CALLBACK (on_zoom_v_out_clicked), self);
  g_signal_connect (self->zoom_v_in_btn, "clicked", G_CALLBACK (on_zoom_v_in_clicked), self);
  g_signal_connect (self->fit_btn, "clicked", G_CALLBACK (on_fit_clicked), self);
  GtkWidget * zh_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (zh_grp, "linked");
  gtk_widget_add_css_class (zh_grp, "vt-linked");
  gtk_box_append (GTK_BOX (zh_grp), GTK_WIDGET (self->zoom_h_out_btn));
  gtk_box_append (GTK_BOX (zh_grp), GTK_WIDGET (self->zoom_h_in_btn));
  gtk_box_append (GTK_BOX (bot), zh_grp);

  GtkWidget * zv_grp = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (zv_grp, "linked");
  gtk_widget_add_css_class (zv_grp, "vt-linked");
  gtk_box_append (GTK_BOX (zv_grp), GTK_WIDGET (self->zoom_v_out_btn));
  gtk_box_append (GTK_BOX (zv_grp), GTK_WIDGET (self->zoom_v_in_btn));
  gtk_box_append (GTK_BOX (bot), zv_grp);
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (self->fit_btn));

  gtk_box_append (GTK_BOX (self), bot);

  GWeakRef * tick_wref = g_new0 (GWeakRef, 1);
  g_weak_ref_init (tick_wref, G_OBJECT (self));
  self->tick_timer_id = g_timeout_add_full (
    G_PRIORITY_DEFAULT, 40, on_tick_timer, tick_wref, tick_ctx_free);
  vocal_tune_widget_refresh (self);
}

static void
vocal_tune_widget_class_init (VocalTuneWidgetClass * klass)
{
  GObjectClass * obj_class = G_OBJECT_CLASS (klass);
  obj_class->dispose = vocal_tune_widget_dispose;
}

VocalTuneWidget *
vocal_tune_widget_new (bool is_popout)
{
  VocalTuneWidget * self = g_object_new (VOCAL_TUNE_WIDGET_TYPE, NULL);
  self->is_popout = is_popout;

  /* In embedded mode, Pop Out lives pinned on the right of vt-mode-bar, and
   * Katnista's real bottom Transport Bar sits directly beneath the editor, so
   * hide redundant transport/time controls and keep the right inspector sleek. */
  gtk_widget_set_visible (GTK_WIDGET (self->popout_btn), FALSE);
  /* Pop-out is Vocal Tune only: no Waveform/Vocal Tune switch there. */
  if (self->view_mode_grp)
    gtk_widget_set_visible (self->view_mode_grp, !is_popout);
  if (self->view_mode_sep)
    gtk_widget_set_visible (self->view_mode_sep, !is_popout);
  gtk_widget_set_visible (GTK_WIDGET (self->play_start_btn), is_popout);
  gtk_widget_set_visible (GTK_WIDGET (self->play_cursor_btn), is_popout);
  gtk_widget_set_visible (GTK_WIDGET (self->stop_btn), is_popout);
  gtk_widget_set_visible (GTK_WIDGET (self->time_label), is_popout);
  gtk_widget_set_visible (GTK_WIDGET (self->bbt_label), is_popout);

  if (self->insp_scroll)
    {
      gtk_widget_set_size_request (
        GTK_WIDGET (self->insp_scroll), is_popout ? 320 : 272, -1);
    }
  const int lbl_w = is_popout ? 108 : 92;
  for (int i = 0; i < 11; i++)
    {
      if (self->sliders[i].label)
        gtk_widget_set_size_request (self->sliders[i].label, lbl_w, -1);
    }
  return self;
}

void
vocal_tune_widget_set_region (
  VocalTuneWidget * self,
  ZRegion *         region,
  VocalTuneMode     preferred_mode,
  bool              force_mode)
{
  g_return_if_fail (Z_IS_VOCAL_TUNE_WIDGET (self));
  self->region = region;
  if (region && region->id.type == REGION_TYPE_AUDIO)
    {
      KatnistaVocalTuneState * st =
        katnista_vocal_tune_get_or_create_for_region (region, preferred_mode);
      if (st && force_mode)
        {
          vocal_tune_set_mode (st, preferred_mode);
          vocal_tune_request_render_async (st);
        }
      /* Default scope is the selected region window. The Full File toggle
       * lets the user widen the view to the whole source audio. */
      self->show_full_clip = false;
      if (self->scope_region_btn)
        {
          self->syncing_ui = true;
          gtk_toggle_button_set_active (self->scope_region_btn, TRUE);
          gtk_toggle_button_set_active (self->scope_full_btn, FALSE);
          self->syncing_ui = false;
        }
      vt_fit_scope (self);
      vt_fit_pitch_axis (self, -1);
    }
  vocal_tune_widget_refresh (self);
}

ZRegion *
vocal_tune_widget_get_region (VocalTuneWidget * self)
{
  return self ? self->region : NULL;
}

bool
vocal_tune_widget_get_metrics (
  VocalTuneWidget *        self,
  VocalTuneWidgetMetrics * out)
{
  g_return_val_if_fail (Z_IS_VOCAL_TUNE_WIDGET (self) && out, false);
  memset (out, 0, sizeof (*out));
  out->sliders_total = 11;
  out->ruler_label_limit = 1;
  if (!self->region || !self->region->vocal_tune || !self->canvas
      || !self->insp_scroll)
    return false;

  KatnistaVocalTuneState * st = self->region->vocal_tune;
  const int w = gtk_widget_get_width (GTK_WIDGET (self));
  const int h = gtk_widget_get_height (GTK_WIDGET (self));
  out->widget_width = w;
  out->widget_height = h;
  const int cw = gtk_widget_get_width (GTK_WIDGET (self->canvas));
  const int ch = gtk_widget_get_height (GTK_WIDGET (self->canvas));
  out->canvas_height = ch;
  out->canvas_plot_height = ch - (int) VT_RULER_HEIGHT;
  out->show_full_clip = self->show_full_clip;

  const double   lx = canvas_left_x (self);
  const double   plot_w = MAX (1.0, (double) cw - lx);
  const size_t   total = vocal_tune_get_source_frames (st);
  const uint32_t sr = vocal_tune_get_sample_rate (st);
  if (total > 0 && sr > 0)
    {
      const double total_sec = (double) total / (double) sr;
      out->total_sec = total_sec;
      out->view_start_sec = self->view_start_norm * total_sec;
      out->view_end_sec =
        (self->view_start_norm + self->view_span_norm) * total_sec;
      int64_t rs = 0, re = 0;
      vt_get_region_window (self, &rs, &re);
      out->region_start_sec = (double) rs / (double) sr;
      out->region_end_sec = (double) re / (double) sr;

      const double step = vt_pick_time_step (self, plot_w);
      const double start_sec = out->view_start_sec;
      const double vis_sec = total_sec * self->view_span_norm;
      const int    max_labels = MAX (2, cw / 64);
      out->ruler_label_limit = max_labels;
      double first_t = floor (start_sec / step) * step;
      int    count = 0;
      for (
        double t = first_t;
        t <= start_sec + vis_sec + step && count < max_labels; t += step)
        {
          int64_t f = (int64_t) llround (t * (double) sr);
          double  x = frame_to_x (self, f, cw);
          if (x < lx || x > (double) cw - 10.0)
            continue;
          count++;
        }
      out->ruler_label_count = count;
    }

  graphene_rect_t insp_b = GRAPHENE_RECT_INIT (0, 0, 0, 0);
  if (!gtk_widget_compute_bounds (
        GTK_WIDGET (self->insp_scroll), GTK_WIDGET (self), &insp_b))
    return true;
  for (int i = 0; i < 11; i++)
    {
      GtkWidget * box = self->sliders[i].box;
      if (!box || !gtk_widget_get_mapped (box) || !gtk_widget_get_visible (box))
        continue;
      graphene_rect_t b;
      if (!gtk_widget_compute_bounds (box, GTK_WIDGET (self), &b))
        continue;
      if (b.size.width < 4.f || b.size.height < 4.f)
        continue;
      if (
        b.origin.x < insp_b.origin.x - 0.5f
        || b.origin.y < insp_b.origin.y - 0.5f
        || b.origin.x + b.size.width
             > insp_b.origin.x + insp_b.size.width + 0.5f
        || b.origin.y + b.size.height
             > insp_b.origin.y + insp_b.size.height + 0.5f)
        continue;
      if (
        b.origin.x < -0.5f || b.origin.y < -0.5f
        || b.origin.x + b.size.width > (float) w + 0.5f
        || b.origin.y + b.size.height > (float) h + 0.5f)
        continue;
      out->sliders_mapped++;
    }
  return true;
}

void
vocal_tune_widget_refresh (VocalTuneWidget * self)
{
  g_return_if_fail (Z_IS_VOCAL_TUNE_WIDGET (self));
  self->syncing_ui = true;

  /* Inline preferences */
  gtk_toggle_button_set_active (self->pref_est_key_btn, self->prefs.estimate_key_scale);
  gtk_toggle_button_set_active (self->pref_no_corr_btn, self->prefs.start_without_correction);
  gtk_toggle_button_set_active (self->pref_last_preset_btn, self->prefs.start_with_last_preset);
  gtk_toggle_button_set_active (self->pref_follow_btn, self->prefs.follow_playhead);
  gtk_drop_down_set_selected (self->pref_auto_anchors_dd, (guint) self->prefs.auto_anchors);

  if (self->region && self->region->vocal_tune)
    {
      KatnistaVocalTuneState * st = self->region->vocal_tune;
      const bool               is_pt =
        (vocal_tune_get_mode (st) == VOCAL_TUNE_MODE_PITCH_AND_TIME);

      gtk_toggle_button_set_active (self->active_btn, vocal_tune_get_active (st));
      gtk_toggle_button_set_active (self->mode_pt_btn, is_pt);
      gtk_toggle_button_set_active (self->mode_to_btn, !is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->undo_btn), vocal_tune_can_undo (st));
      gtk_widget_set_sensitive (GTK_WIDGET (self->redo_btn), vocal_tune_can_redo (st));

      gtk_toggle_button_set_active (self->tool_select_btn, self->tool == VT_TOOL_SELECT);
      gtk_toggle_button_set_active (self->tool_split_btn, self->tool == VT_TOOL_SPLIT);
      gtk_toggle_button_set_active (self->tool_erase_btn, self->tool == VT_TOOL_ERASE);
      gtk_widget_set_sensitive (GTK_WIDGET (self->tool_split_btn), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->tool_erase_btn), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->select_all_btn), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->key_dd), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->scale_dd), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->snap_dd), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->detect_key_btn), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->eng_r3_btn), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->eng_psola_btn), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->sibilance_btn), is_pt);
      gtk_widget_set_sensitive (GTK_WIDGET (self->export_midi_btn), is_pt);

      gtk_drop_down_set_selected (self->key_dd, (guint) vocal_tune_get_key (st));
      gtk_drop_down_set_selected (self->scale_dd, (guint) vocal_tune_get_scale (st));
      gtk_drop_down_set_selected (self->snap_dd, (guint) vocal_tune_get_snap (st));
      gtk_toggle_button_set_active (
        self->eng_r3_btn, vocal_tune_get_engine (st) == VOCAL_TUNE_ENGINE_R3_FINER);
      gtk_toggle_button_set_active (
        self->eng_psola_btn, vocal_tune_get_engine (st) == VOCAL_TUNE_ENGINE_PSOLA);
      gtk_toggle_button_set_active (
        self->sibilance_btn, vocal_tune_get_sibilance_protect (st));

      bool                pq_app = true;
      VocalTuneNoteParams p = vocal_tune_get_active_params (st, &pq_app);

      update_slider_row_display (
        &self->sliders[0], vocal_tune_get_note_sensitivity (st), is_pt, false);
      update_slider_row_display (&self->sliders[1], p.retune_time_ms, is_pt, false);
      update_slider_row_display (&self->sliders[2], p.retune_amount_pct, is_pt, false);
      update_slider_row_display (
        &self->sliders[3], p.pitch_quantization_pct, is_pt && pq_app, is_pt && !pq_app);
      update_slider_row_display (
        &self->sliders[4],
        is_pt ? p.volume_db : vocal_tune_get_global_volume_db (st), true, false);
      update_slider_row_display (&self->sliders[5], p.formant_correction_pct, is_pt, false);
      update_slider_row_display (&self->sliders[6], p.formant_shift_st, is_pt, false);
      update_slider_row_display (&self->sliders[7], p.vibrato_depth_pct, is_pt, false);
      update_slider_row_display (&self->sliders[8], p.vibrato_rate_hz, is_pt, false);
      update_slider_row_display (&self->sliders[9], p.vibrato_pre_delay_ms, is_pt, false);
      update_slider_row_display (&self->sliders[10], p.vibrato_rate_delay_ms, is_pt, false);
    }

  self->syncing_ui = false;
  redraw_all (self);
}

void
vocal_tune_widget_set_close_callback (
  VocalTuneWidget * self,
  VocalTuneCloseCb  cb,
  void *            user_data)
{
  if (!self)
    return;
  self->close_cb = cb;
  self->close_cb_data = user_data;
}

void
vocal_tune_widget_set_show_waveform_callback (
  VocalTuneWidget *        self,
  VocalTuneShowWaveformCb  cb,
  void *                   user_data)
{
  if (!self)
    return;
  self->show_waveform_cb = cb;
  self->show_waveform_cb_data = user_data;
}

static gboolean
on_popout_close_request (GtkWindow * win, gpointer user_data)
{
  (void) win;
  (void) user_data;
  g_popout_win = NULL;
  g_popout_widget = NULL;
  return FALSE;
}

GtkWindow *
vocal_tune_open_popout_window (
  ZRegion *     region,
  VocalTuneMode mode,
  bool          force_mode,
  GtkWindow *   transient_parent)
{
  if (!g_popout_win)
    {
      g_popout_win = GTK_WINDOW (gtk_window_new ());
      gtk_window_set_title (g_popout_win, "Katnista Vocal Tune");
      gtk_window_set_default_size (g_popout_win, 1280, 720);
      if (transient_parent)
        gtk_window_set_transient_for (g_popout_win, transient_parent);
      g_popout_widget = vocal_tune_widget_new (true);
      gtk_window_set_child (g_popout_win, GTK_WIDGET (g_popout_widget));
      g_signal_connect (
        g_popout_win, "close-request", G_CALLBACK (on_popout_close_request), NULL);
    }

  if (region)
    {
      char * title = g_strdup_printf (
        "Katnista Vocal Tune — %s", region->name ? region->name : "Audio Clip");
      gtk_window_set_title (g_popout_win, title);
      g_free (title);
      vocal_tune_widget_set_region (g_popout_widget, region, mode, force_mode);
    }

  gtk_window_present (g_popout_win);
  return g_popout_win;
}
