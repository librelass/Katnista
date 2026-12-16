// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#ifndef __GUI_WIDGETS_VOCAL_TUNE_WIDGET_H__
#define __GUI_WIDGETS_VOCAL_TUNE_WIDGET_H__

#include <gtk/gtk.h>

#include "dsp/vocal_tune.h"

typedef struct ZRegion ZRegion;

#define VOCAL_TUNE_WIDGET_TYPE (vocal_tune_widget_get_type ())
G_DECLARE_FINAL_TYPE (
  VocalTuneWidget,
  vocal_tune_widget,
  Z,
  VOCAL_TUNE_WIDGET,
  GtkBox)

/**
 * Creates a new VocalTuneWidget (is_popout=false for embedded Clip Editor,
 * is_popout=true for standalone Pop-Out GtkWindow).
 */
VocalTuneWidget *
vocal_tune_widget_new (bool is_popout);

/**
 * Binds an audio ZRegion (initializing KatnistaVocalTuneState if needed) and
 * refreshes all UI controls & canvas.
 */
void
vocal_tune_widget_set_region (
  VocalTuneWidget * self,
  ZRegion *         region,
  VocalTuneMode     preferred_mode,
  bool              force_mode);

/**
 * Returns the currently bound audio region (or NULL).
 */
ZRegion *
vocal_tune_widget_get_region (VocalTuneWidget * self);

/**
 * Refreshes all UI controls, parameter sliders, and redraws canvas + overview.
 */
void
vocal_tune_widget_refresh (VocalTuneWidget * self);

/**
 * Opens (or raises) the standalone Pop-Out Katnista Vocal Tune window for the
 * given audio region and mode.
 */
GtkWindow *
vocal_tune_open_popout_window (
  ZRegion *     region,
  VocalTuneMode mode,
  bool          force_mode,
  GtkWindow *   transient_parent);

/**
 * Callback invoked when user clicks Close inside the embedded widget.
 */
typedef void (*VocalTuneCloseCb) (void * user_data);

void
vocal_tune_widget_set_close_callback (
  VocalTuneWidget * self,
  VocalTuneCloseCb  cb,
  void *            user_data);

/**
 * Callback invoked when user clicks "Waveform" inside the widget (embedded mode).
 */
typedef void (*VocalTuneShowWaveformCb) (void * user_data);

void
vocal_tune_widget_set_show_waveform_callback (
  VocalTuneWidget *        self,
  VocalTuneShowWaveformCb  cb,
  void *                   user_data);

/**
 * Layout / viewport metrics for verification (ruler label density, all 11
 * slider rows mapped inside the inspector viewport, canvas plot height, and
 * current view vs region scope in seconds).
 */
typedef struct VocalTuneWidgetMetrics
{
  int    ruler_label_count;
  int    ruler_label_limit;
  int    sliders_mapped;
  int    sliders_total;
  int    canvas_plot_height;
  int    canvas_height;
  int    widget_width;
  int    widget_height;
  double view_start_sec;
  double view_end_sec;
  double region_start_sec;
  double region_end_sec;
  double total_sec;
  bool   show_full_clip;
} VocalTuneWidgetMetrics;

bool
vocal_tune_widget_get_metrics (
  VocalTuneWidget *        self,
  VocalTuneWidgetMetrics * out);

#endif /* __GUI_WIDGETS_VOCAL_TUNE_WIDGET_H__ */
