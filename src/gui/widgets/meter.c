// SPDX-FileCopyrightText: © 2018-2024 Alexandros Theodotou <alex@zrythm.org>
// SPDX-License-Identifier: LicenseRef-ZrythmLicense

#include "dsp/channel.h"
#include "dsp/engine.h"
#include "dsp/meter.h"
#include "gui/widgets/fader.h"
#include "gui/widgets/meter.h"
#include "project.h"
#include "utils/color.h"
#include "utils/gtk.h"
#include "utils/math.h"
#include "utils/objects.h"
#include "utils/ui.h"
#include "zrythm_app.h"

G_DEFINE_TYPE (MeterWidget, meter_widget, GTK_TYPE_WIDGET)

static void
meter_snapshot (GtkWidget * widget, GtkSnapshot * snapshot)
{
  MeterWidget * self = Z_METER_WIDGET (widget);

  float width = (float) gtk_widget_get_width (widget);
  float height = (float) gtk_widget_get_height (widget);

  /* get values */
  float peak = self->meter_peak;
  float meter_val = self->meter_val;

  float value_px = height * meter_val;
  if (value_px < 0)
    value_px = 0;

#if 0
  GdkRGBA     bar_color = { 0, 0, 0, 1 };
  float       intensity = meter_val;
  const float intensity_inv = 1.f - intensity;
  bar_color.red =
    intensity_inv * self->end_color.red + intensity * self->start_color.red;
  bar_color.green =
    intensity_inv * self->end_color.green + intensity * self->start_color.green;
  bar_color.blue =
    intensity_inv * self->end_color.blue + intensity * self->start_color.blue;

  GdkRGBA color4;
  color_morph (&UI_COLORS->bright_green, &bar_color, 0.5f, &color4);
  color4.alpha = 1.f;
#endif

  /* Always draw sleek recessed vertical meter track (Mantle #181825 + subtle border) */
  graphene_rect_t track_rect = GRAPHENE_RECT_INIT (0.f, 0.f, width, height);
  GskRoundedRect  rounded_track;
  gsk_rounded_rect_init_from_rect (&rounded_track, &track_rect, 2.f);

  GdkRGBA track_bg = Z_GDK_RGBA_INIT (0.094f, 0.094f, 0.145f, 1.f);
  gtk_snapshot_push_rounded_clip (snapshot, &rounded_track);
  gtk_snapshot_append_color (snapshot, &track_bg, &track_rect);

  if (value_px > 0.5f)
    {
      /* Catppuccin Mocha semantic meter gradient: Red / Yellow / Green */
      GskColorStop stop1, stop2, stop3;
      stop1.offset = 0;
      gdk_rgba_parse (&stop1.color, "#f38ba8");
      stop2.offset = 0.5f;
      gdk_rgba_parse (&stop2.color, "#f9e2af");
      stop3.offset = 1.f;
      gdk_rgba_parse (&stop3.color, "#a6e3a1");
      GskColorStop stops[] = {
        stop1,
        stop2,
        stop3,
      };

      /* used to stretch the gradient a little bit to make it look alive */
      float value_px_for_gradient = (1 - value_px) * 0.02f;

      gtk_snapshot_append_linear_gradient (
        snapshot, &GRAPHENE_RECT_INIT (0.f, height - value_px, width, value_px),
        &GRAPHENE_POINT_INIT (0.f, width),
        &GRAPHENE_POINT_INIT (0, height - value_px_for_gradient), stops,
        G_N_ELEMENTS (stops));

      /* draw meter line (Catppuccin Crust #11111b) */
      gtk_snapshot_append_color (
        snapshot, &Z_GDK_RGBA_INIT (0.067f, 0.067f, 0.106f, 1.f),
        &GRAPHENE_RECT_INIT (0.f, height - value_px, width, 1));
    }

  /* draw peak only when signal is present (no orphaned bottom dash when silent) */
  if (peak > 0.001f)
    {
      float   peak_amp = math_get_amp_val_from_fader (peak);
      GdkRGBA color;
      if (peak_amp > 1.f && self->meter->port->id.type == TYPE_AUDIO)
        {
          /* Catppuccin Red #f38ba8 clip peak */
          color = Z_GDK_RGBA_INIT (0.953f, 0.545f, 0.659f, 1.f);
        }
      else
        {
          /* Catppuccin Subtext0 #a6adc8 peak indicator */
          color =
            Z_GDK_RGBA_INIT (0.651f, 0.678f, 0.784f, 0.75f + 0.25f * peak);
        }
      float peak_px = peak * height;
      gtk_snapshot_append_color (
        snapshot, &color,
        &GRAPHENE_RECT_INIT (0.f, MAX (0.f, height - peak_px), width, 2));
    }

  gtk_snapshot_pop (snapshot);

  /* Subtle 1px alpha(Surface1 #45475a, 0.35) outer border */
  GdkRGBA border_color = Z_GDK_RGBA_INIT (0.271f, 0.278f, 0.353f, 0.35f);
  float   border_widths[4] = { 1.f, 1.f, 1.f, 1.f };
  GdkRGBA border_colors[4] = {
    border_color, border_color, border_color, border_color
  };
  gtk_snapshot_append_border (
    snapshot, &rounded_track, border_widths, border_colors);

  self->last_meter_val = self->meter_val;
  self->last_meter_peak = self->meter_peak;
}

static void
on_crossing (GtkWidget * widget, GdkEvent * event)
{
  MeterWidget * self = Z_METER_WIDGET (widget);
  GdkEventType  type = gdk_event_get_event_type (event);
  if (type == GDK_ENTER_NOTIFY)
    {
      self->hover = 1;
    }
  else if (type == GDK_LEAVE_NOTIFY)
    {
      self->hover = 0;
    }
  gtk_widget_queue_draw (widget);
}

static gboolean
tick_cb (GtkWidget * widget, GdkFrameClock * frame_clock, MeterWidget * self)
{
  if (
    gtk_widget_get_mapped (GTK_WIDGET (self)) && AUDIO_ENGINE->activated
    && engine_get_run (AUDIO_ENGINE))
    {
      meter_get_value (
        self->meter, AUDIO_VALUE_FADER, &self->meter_val, &self->meter_peak);
    }
  else
    {
      /* not mapped, skipping dsp */
    }

  if (
    !math_floats_equal (self->meter_val, self->last_meter_val)
    || !math_floats_equal (self->meter_peak, self->last_meter_peak))
    {
      gtk_widget_queue_draw (widget);
    }

  return G_SOURCE_CONTINUE;
}

#if 0
/*
 * Timeout to "run" the meter.
 */
static int
meter_timeout (
  void * data)
{
  MeterWidget * self = (MeterWidget *) data;

  if (GTK_IS_WIDGET (self))
    {
      if (self->meter
          &&
          gtk_widget_get_mapped (GTK_WIDGET (self))
          && AUDIO_ENGINE->activated
          && engine_get_run (AUDIO_ENGINE))
        {
          meter_get_value (
            self->meter, AUDIO_VALUE_FADER,
            &self->meter_val,
            &self->meter_peak);
        }
      else
        {
          /* not mapped, skipping dsp */
        }

      return G_SOURCE_CONTINUE;
    }
  else
    return G_SOURCE_REMOVE;
}
#endif

void
meter_widget_setup (MeterWidget * self, Port * port, bool small)
{
  if (self->meter)
    {
      meter_free (self->meter);
    }
  self->meter = meter_new_for_port (port);
  g_return_if_fail (self->meter);

  /* set size */
  int width = small ? 4 : 8;
  if (port->id.type == TYPE_EVENT)
    {
      width = small ? 6 : 10;
    }
  gtk_widget_set_size_request (GTK_WIDGET (self), width, -1);

  /* connect signals */
#if 0
  g_signal_connect (
    G_OBJECT (self), "enter-notify-event",
    G_CALLBACK (on_crossing),  self);
  g_signal_connect (
    G_OBJECT(self), "leave-notify-event",
    G_CALLBACK (on_crossing),  self);
#endif
  (void) on_crossing;

  gtk_widget_add_tick_callback (
    GTK_WIDGET (self), (GtkTickCallback) tick_cb, self, NULL);

  char buf[1200];
  port_get_full_designation (port, buf);
  /*g_debug ("meter widget set up for %s", buf);*/
}

/**
 * Creates a new MeterWidget and binds it to the given port.
 *
 * @param port Port this meter is for.
 */
MeterWidget *
meter_widget_new (Port * port, int width)
{
  MeterWidget * self = g_object_new (METER_WIDGET_TYPE, NULL);

  meter_widget_setup (self, port, true);

  return self;
}

static void
finalize (MeterWidget * self)
{
  object_free_w_func_and_null (meter_free, self->meter);

  G_OBJECT_CLASS (meter_widget_parent_class)->finalize (G_OBJECT (self));
}

static void
meter_widget_init (MeterWidget * self)
{
  self->start_color = UI_COLORS->z_yellow;
  self->end_color = UI_COLORS->bright_green;
  gtk_accessible_update_property (
    GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_VALUE_MAX, 2.0,
    GTK_ACCESSIBLE_PROPERTY_VALUE_MIN, 0.0, GTK_ACCESSIBLE_PROPERTY_VALUE_NOW,
    1.0, -1);
}

static void
meter_widget_class_init (MeterWidgetClass * _klass)
{
  GtkWidgetClass * wklass = GTK_WIDGET_CLASS (_klass);
  wklass->snapshot = meter_snapshot;
  gtk_widget_class_set_css_name (wklass, "meter");
  gtk_widget_class_set_accessible_role (wklass, GTK_ACCESSIBLE_ROLE_METER);

  GObjectClass * oklass = G_OBJECT_CLASS (_klass);
  oklass->finalize = (GObjectFinalizeFunc) finalize;
}
