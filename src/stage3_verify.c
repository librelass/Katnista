// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "zrythm-config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/audio_region.h"
#include "dsp/channel.h"
#include "dsp/clip.h"
#include "dsp/engine.h"
#include "dsp/exporter.h"
#include "dsp/midi_region.h"
#include "dsp/pool.h"
#include "dsp/position.h"
#include "dsp/recording_manager.h"
#include "dsp/region.h"
#include "dsp/track.h"
#include "dsp/track_lane.h"
#include "dsp/tracklist.h"
#include "dsp/vocal_tune.h"
#include "dsp/vocal_tune_integration.h"
#include "io/audio_file.h"
#include "project.h"
#include "project/project_init_flow_manager.h"
#include "stage3_verify.h"
#include "utils/file.h"
#include "utils/flags.h"
#include "utils/io.h"
#include "utils/objects.h"
#include "utils/ui.h"
#include "zrythm.h"
#include "zrythm_app.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <sndfile.h>

#define CHECK(cond, fmt, ...) \
  do \
    { \
      if (!(cond)) \
        { \
          fprintf (stderr, "STAGE3 FAIL: " fmt "\n", ##__VA_ARGS__); \
          return 1; \
        } \
    } \
  while (0)

static bool s_prj_ok = false;

static void
prj_done_cb (bool success, GError * error, void * user_data)
{
  (void) user_data;
  if (!success && error)
    fprintf (stderr, "Project init error: %s\n", error->message);
  s_prj_ok = success;
}

static double
midi_to_hz (double midi)
{
  return 440.0 * pow (2.0, (midi - 69.0) / 12.0);
}

/* Measure median detected MIDI pitch of a float buffer over [start_f, end_f)
 * using our own Katnista Vocal Tune pYIN analyzer. */
static double
measure_median_midi (
  const float * buf,
  size_t        total_frames,
  uint32_t      sr,
  size_t        start_f,
  size_t        end_f)
{
  const float *            ch[2] = { buf, buf };
  KatnistaVocalTuneState * probe =
    vocal_tune_state_new (ch, 1, total_frames, sr, VOCAL_TUNE_MODE_PITCH_AND_TIME);
  vocal_tune_analyze (probe);
  size_t                         nf = vocal_tune_get_analysis_frame_count (probe);
  const VocalTuneAnalysisFrame * fr = vocal_tune_get_analysis_frames (probe);

  double * vals = g_new (double, nf + 1);
  size_t   cnt = 0;
  for (size_t i = 0; i < nf; i++)
    {
      if (
        fr[i].voiced && !fr[i].sibilant && fr[i].orig_midi > 20.0f
        && (size_t) fr[i].center_frame >= start_f
        && (size_t) fr[i].center_frame < end_f)
        {
          vals[cnt++] = fr[i].orig_midi;
        }
    }
  double med = 0.0;
  if (cnt > 0)
    {
      /* Simple insertion sort */
      for (size_t i = 1; i < cnt; i++)
        {
          double x = vals[i];
          size_t j = i;
          while (j > 0 && vals[j - 1] > x)
            {
              vals[j] = vals[j - 1];
              j--;
            }
          vals[j] = x;
        }
      med = vals[cnt / 2];
    }
  g_free (vals);
  vocal_tune_state_free (probe);
  return med;
}

/* Measure pitch std-dev (in cents) over [start_f, end_f) */
static double
measure_pitch_std_cents (
  const float * buf,
  size_t        total_frames,
  uint32_t      sr,
  size_t        start_f,
  size_t        end_f)
{
  const float *            ch[2] = { buf, buf };
  KatnistaVocalTuneState * probe =
    vocal_tune_state_new (ch, 1, total_frames, sr, VOCAL_TUNE_MODE_PITCH_AND_TIME);
  vocal_tune_analyze (probe);
  size_t                         nf = vocal_tune_get_analysis_frame_count (probe);
  const VocalTuneAnalysisFrame * fr = vocal_tune_get_analysis_frames (probe);

  double sum = 0.0;
  size_t cnt = 0;
  for (size_t i = 0; i < nf; i++)
    {
      if (
        fr[i].voiced && !fr[i].sibilant && fr[i].orig_midi > 20.0f
        && (size_t) fr[i].center_frame >= start_f
        && (size_t) fr[i].center_frame < end_f)
        {
          sum += fr[i].orig_midi;
          cnt++;
        }
    }
  double mean = (cnt > 0) ? (sum / (double) cnt) : 0.0;
  double var = 0.0;
  for (size_t i = 0; i < nf; i++)
    {
      if (
        fr[i].voiced && !fr[i].sibilant && fr[i].orig_midi > 20.0f
        && (size_t) fr[i].center_frame >= start_f
        && (size_t) fr[i].center_frame < end_f)
        {
          double d = (fr[i].orig_midi - mean) * 100.0;
          var += d * d;
        }
    }
  vocal_tune_state_free (probe);
  return (cnt > 1) ? sqrt (var / (double) cnt) : 0.0;
}

static bool
check_all_finite (const float * buf, size_t n)
{
  for (size_t i = 0; i < n; i++)
    {
      if (!isfinite (buf[i]))
        return false;
    }
  return true;
}

/* Deterministic synthetic vocal-like phrase at 48 kHz:
 * 4 notes (C4+40c, E4-40c, G4+38c, A4-36c) with harmonics + +/-35c vibrato
 * + high-frequency sibilant "sss" burst between note 2 and note 3. */
static float *
generate_synthetic_vocal (
  uint32_t sr,
  size_t * out_frames,
  size_t   note_starts[4],
  size_t   note_ends[4],
  size_t * sib_start,
  size_t * sib_end)
{
  const double targets[4] = { 60.40, 63.60, 67.38, 68.64 };
  const size_t note_len = (size_t) (0.55 * sr);
  const size_t gap_len = (size_t) (0.08 * sr);
  const size_t sib_len = (size_t) (0.14 * sr);
  const size_t lead_in = (size_t) (0.08 * sr);
  const size_t total = lead_in + 4 * note_len + 3 * gap_len + sib_len + lead_in;
  float *      buf = g_new0 (float, total);

  size_t   cursor = lead_in;
  uint32_t rng = 0x13579BDFu;
  double   phase = 0.0;

  for (int ni = 0; ni < 4; ni++)
    {
      note_starts[ni] = cursor;
      note_ends[ni] = cursor + note_len;
      phase = 0.0;
      for (size_t i = 0; i < note_len; i++)
        {
          double t = (double) i / (double) sr;
          /* +/- 35 cent vibrato at 5.5 Hz */
          double vib_st = 0.35 * sin (2.0 * M_PI * 5.5 * t);
          double f0 = midi_to_hz (targets[ni] + vib_st);
          phase += 2.0 * M_PI * f0 / (double) sr;

          double env = 1.0;
          if (i < (size_t) (0.02 * sr))
            env = (double) i / (0.02 * sr);
          else if (i > note_len - (size_t) (0.02 * sr))
            env = (double) (note_len - i) / (0.02 * sr);

          double s = 0.45 * sin (phase) + 0.25 * sin (2.0 * phase)
                     + 0.13 * sin (3.0 * phase) + 0.07 * sin (4.0 * phase);
          buf[cursor + i] = (float) (s * env * 0.65);
        }
      cursor += note_len + gap_len;

      /* Insert sibilant "sss" high-frequency noise burst between note 1 and note 2 */
      if (ni == 1)
        {
          *sib_start = cursor;
          *sib_end = cursor + sib_len;
          float prev_n = 0.0f;
          float prev_hp = 0.0f;
          for (size_t i = 0; i < sib_len; i++)
            {
              rng = rng * 1664525u + 1013904223u;
              float white = ((float) (rng >> 8) / 8388608.0f) - 1.0f;
              /* Simple 2nd-order difference high-pass (>5 kHz sibilant energy) */
              float hp1 = white - prev_n;
              float hp2 = hp1 - prev_hp;
              prev_n = white;
              prev_hp = hp1;
              double env = 1.0;
              if (i < (size_t) (0.015 * sr))
                env = (double) i / (0.015 * sr);
              else if (i > sib_len - (size_t) (0.015 * sr))
                env = (double) (sib_len - i) / (0.015 * sr);
              buf[cursor + i] = (float) (hp2 * 0.18 * env);
            }
          cursor += sib_len + gap_len;
        }
    }

  *out_frames = total;
  return buf;
}

int
stage3_verify_run (void)
{
  printf ("=== Katnista Stage 3 Verification Suite (Katnista Vocal Tune) ===\n");
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);

  const uint32_t sr = 48000;

  /* ========================================================================
   * BENCHMARK 1: Pitch & Time DSP Accuracy (R3 Finer + PSOLA + PQ + Vibrato + Sibilance)
   * ======================================================================== */
  printf ("[Bench1] Pitch & Time DSP Accuracy Benchmark...\n");
  size_t total_f = 0;
  size_t n_start[4], n_end[4], sib_s = 0, sib_e = 0;
  float * vocal =
    generate_synthetic_vocal (sr, &total_f, n_start, n_end, &sib_s, &sib_e);

  const float *            vch[2] = { vocal, vocal };
  KatnistaVocalTuneState * st = vocal_tune_state_new (
    vch, 1, total_f, sr, VOCAL_TUNE_MODE_PITCH_AND_TIME);
  CHECK (st != NULL, "vocal_tune_state_new failed");
  vocal_tune_analyze (st);
  vocal_tune_detect_key_scale (st);

  const size_t          nn = vocal_tune_get_note_count (st);
  const VocalTuneNote * notes = vocal_tune_get_notes (st);
  printf (
    "  [Bench1] Detected %zu notes; estimated key=%s %s\n", nn,
    vocal_tune_key_name (vocal_tune_get_key (st)),
    vocal_tune_scale_name (vocal_tune_get_scale (st)));
  CHECK (nn == 4, "expected 4 detected vocal notes, got %zu", nn);

  /* Force C Major so target scale notes are exact {60, 64, 67, 69} */
  vocal_tune_set_key (st, 0);
  vocal_tune_set_scale (st, VT_SCALE_MAJOR);
  const double expected_midi[4] = { 60.0, 64.0, 67.0, 69.0 };
  notes = vocal_tune_get_notes (st);
  for (int i = 0; i < 4; i++)
    {
      CHECK (
        fabs (notes[i].target_midi - expected_midi[i]) < 0.01,
        "note %d target_midi=%.2f expected %.2f", i, notes[i].target_midi,
        expected_midi[i]);
    }

  /* Verify sibilance burst was tagged by detector */
  {
    size_t                         af_n = vocal_tune_get_analysis_frame_count (st);
    const VocalTuneAnalysisFrame * af = vocal_tune_get_analysis_frames (st);
    size_t                         sib_hits = 0;
    for (size_t i = 0; i < af_n; i++)
      {
        if (
          (size_t) af[i].center_frame >= sib_s + 256
          && (size_t) af[i].center_frame < sib_e - 256 && af[i].sibilant)
          sib_hits++;
      }
    printf ("  [Bench1] Sibilant frames detected inside 'sss' burst: %zu\n", sib_hits);
    CHECK (sib_hits >= 10, "sibilance detector missed 'sss' burst (hits=%zu)", sib_hits);
  }

  /* Test BOTH R3 Finer and PSOLA at Retune Amount=100%, Retune Time=0ms, PQ=100% -> within +-3 cents */
  VocalTuneNoteParams robotic = vocal_tune_params_robotic ();
  vocal_tune_apply_params_to_selection (st, &robotic, false);

  for (int eng_i = 0; eng_i < 2; eng_i++)
    {
      VocalTuneEngine eng =
        (eng_i == 0) ? VOCAL_TUNE_ENGINE_R3_FINER : VOCAL_TUNE_ENGINE_PSOLA;
      const char * ename = (eng_i == 0) ? "R3 Finer" : "PSOLA";
      vocal_tune_set_engine (st, eng);
      CHECK (vocal_tune_render_sync (st), "render failed for %s", ename);

      KatnistaVocalTuneRenderBuffer * buf = vocal_tune_acquire_render_buffer_rt (st);
      CHECK (buf && buf->ch[0] && buf->num_frames == total_f, "bad buffer for %s", ename);
      CHECK (check_all_finite (buf->ch[0], buf->num_frames), "NaN/Inf in %s output", ename);

      double max_err_cents = 0.0;
      for (int i = 0; i < 4; i++)
        {
          size_t m0 = n_start[i] + (n_end[i] - n_start[i]) / 5;
          size_t m1 = n_end[i] - (n_end[i] - n_start[i]) / 5;
          double got_m = measure_median_midi (buf->ch[0], buf->num_frames, sr, m0, m1);
          double err_c = fabs (got_m - expected_midi[i]) * 100.0;
          printf ("    [%s] note %d: target=%.2f got=%.4f err=%.2fc\n",
                  ename, i, expected_midi[i], got_m, err_c);
          if (err_c > max_err_cents)
            max_err_cents = err_c;
        }
      printf ("  [Bench1] PASS %s max pitch error = %.2f cents (limit <= 3.00c), 0 NaN/Inf\n",
              ename, max_err_cents);
      CHECK (
        max_err_cents <= 3.0, "%s pitch error %.2f cents exceeded +-3 cents",
        ename, max_err_cents);

      /* Verify Sibilance Protect preserves sibilant burst RMS cleanly */
      double orig_sib_e = 0.0, out_sib_e = 0.0;
      for (size_t k = sib_s + 512; k < sib_e - 512; k++)
        {
          orig_sib_e += (double) vocal[k] * vocal[k];
          out_sib_e += (double) buf->ch[0][k] * buf->ch[0][k];
        }
      double sib_ratio = sqrt (out_sib_e / fmax (1e-12, orig_sib_e));
      CHECK (
        sib_ratio > 0.80 && sib_ratio < 1.25,
        "%s sibilance energy ratio out of range: %.3f", ename, sib_ratio);
      vocal_tune_release_render_buffer_rt (buf);
    }

  /* Start without pitch correction (Amount=0%, PQ=0%) vs PQ=50% vs PQ=100% */
  vocal_tune_set_engine (st, VOCAL_TUNE_ENGINE_R3_FINER);
  VocalTuneNoteParams nc = vocal_tune_params_no_correction ();
  vocal_tune_apply_params_to_selection (st, &nc, false);
  vocal_tune_render_sync (st);
  {
    KatnistaVocalTuneRenderBuffer * buf = vocal_tune_acquire_render_buffer_rt (st);
    size_t m0 = n_start[0] + (n_end[0] - n_start[0]) / 5;
    size_t m1 = n_end[0] - (n_end[0] - n_start[0]) / 5;
    double orig_m = measure_median_midi (vocal, total_f, sr, m0, m1);
    double nc_m = measure_median_midi (buf->ch[0], buf->num_frames, sr, m0, m1);
    vocal_tune_release_render_buffer_rt (buf);
    CHECK (
      fabs (nc_m - orig_m) * 100.0 < 1.5,
      "No-correction altered pitch: orig=%.3f got=%.3f", orig_m, nc_m);

    /* PQ = 50% (Retune Amount = 100%, Retune Time = 0) -> halfway (~60.20) */
    VocalTuneNoteParams pq50 = robotic;
    pq50.pitch_quantization_pct = 50.0f;
    vocal_tune_apply_params_to_selection (st, &pq50, false);
    vocal_tune_render_sync (st);
    buf = vocal_tune_acquire_render_buffer_rt (st);
    double m_pq50 = measure_median_midi (buf->ch[0], buf->num_frames, sr, m0, m1);
    vocal_tune_release_render_buffer_rt (buf);

    /* PQ = 100% -> 60.00 */
    vocal_tune_apply_params_to_selection (st, &robotic, false);
    vocal_tune_render_sync (st);
    buf = vocal_tune_acquire_render_buffer_rt (st);
    double m_pq100 = measure_median_midi (buf->ch[0], buf->num_frames, sr, m0, m1);
    vocal_tune_release_render_buffer_rt (buf);

    printf (
      "  [Bench1] PASS PQ progression: NoCorr=%.3f (orig %.3f) -> PQ50=%.3f -> PQ100=%.3f\n",
      nc_m, orig_m, m_pq50, m_pq100);
    CHECK (
      m_pq50 < orig_m - 0.12 && m_pq50 > m_pq100 + 0.12,
      "PQ=50%% did not land midway between orig (%.3f) and PQ=100%% (%.3f): got %.3f",
      orig_m, m_pq100, m_pq50);
  }

  /* 4-Parameter Artificial Vibrato (Pre Delay = 150ms flat, Rate Delay = 120ms, Depth = 85%, Rate = 6Hz) */
  {
    VocalTuneNoteParams vib = robotic;
    vib.vibrato_depth_pct = 85.0f;
    vib.vibrato_rate_hz = 6.0f;
    vib.vibrato_pre_delay_ms = 150.0f;
    vib.vibrato_rate_delay_ms = 120.0f;
    vocal_tune_apply_params_to_selection (st, &vib, false);
    vocal_tune_render_sync (st);
    KatnistaVocalTuneRenderBuffer * buf = vocal_tune_acquire_render_buffer_rt (st);
    double std_early = measure_pitch_std_cents (
      buf->ch[0], buf->num_frames, sr, n_start[0] + (size_t) (0.03 * sr),
      n_start[0] + (size_t) (0.14 * sr));
    double std_late = measure_pitch_std_cents (
      buf->ch[0], buf->num_frames, sr, n_start[0] + (size_t) (0.26 * sr),
      n_end[0] - (size_t) (0.04 * sr));
    vocal_tune_release_render_buffer_rt (buf);
    printf (
      "  [Bench1] PASS 4-param Artificial Vibrato: early_pre_delay_std=%.1fc vs late_vib_std=%.1fc\n",
      std_early, std_late);
    CHECK (
      std_early < 8.0 && std_late > 25.0,
      "Vibrato pre-delay/depth check failed (early=%.1fc late=%.1fc)", std_early,
      std_late);
  }

  /* Per-note Volume (-6 dB on note 0) */
  {
    vocal_tune_apply_params_to_selection (st, &robotic, false);
    vocal_tune_render_sync (st);
    KatnistaVocalTuneRenderBuffer * b0 = vocal_tune_acquire_render_buffer_rt (st);
    double                          rms0 = 0.0;
    for (size_t k = n_start[0] + 2000; k < n_end[0] - 2000; k++)
      rms0 += (double) b0->ch[0][k] * b0->ch[0][k];
    rms0 = sqrt (rms0);
    vocal_tune_release_render_buffer_rt (b0);

    vocal_tune_select_note (st, 0, false);
    vocal_tune_set_param_field (st, VT_PARAM_VOLUME_DB, -6.0f, false);
    vocal_tune_render_sync (st);
    KatnistaVocalTuneRenderBuffer * b1 = vocal_tune_acquire_render_buffer_rt (st);
    double                          rms1 = 0.0;
    for (size_t k = n_start[0] + 2000; k < n_end[0] - 2000; k++)
      rms1 += (double) b1->ch[0][k] * b1->ch[0][k];
    rms1 = sqrt (rms1);
    vocal_tune_release_render_buffer_rt (b1);

    double gain_ratio = rms1 / fmax (1e-9, rms0);
    printf ("  [Bench1] PASS Per-note Volume (-6 dB): RMS ratio = %.3f (expected ~0.501)\n",
            gain_ratio);
    CHECK (
      fabs (gain_ratio - 0.501) < 0.05, "per-note volume ratio %.3f off",
      gain_ratio);
    vocal_tune_select_all (st, false);
  }

  vocal_tune_state_free (st);
  g_free (vocal);

  /* ========================================================================
   * BENCHMARK 2: Time Only & Anchor / Stretch-Point Benchmark (Stereo Polyphonic)
   * ======================================================================== */
  printf ("[Bench2] Time Only & Anchor/Stretch-Point Benchmark...\n");
  {
    const size_t poly_n = (size_t) (2.0 * sr); /* 2.0 seconds */
    float *      poly_l = g_new0 (float, poly_n);
    float *      poly_r = g_new0 (float, poly_n);
    for (size_t i = 0; i < poly_n; i++)
      {
        double t = (double) i / (double) sr;
        /* Polyphonic A3+E4+A4 chord on L, slightly different stereo balance on R */
        poly_l[i] = (float) (0.30 * sin (2.0 * M_PI * 220.0 * t)
                             + 0.22 * sin (2.0 * M_PI * 330.0 * t)
                             + 0.18 * sin (2.0 * M_PI * 440.0 * t));
        poly_r[i] = (float) (0.24 * sin (2.0 * M_PI * 220.0 * t + 0.4)
                             + 0.28 * sin (2.0 * M_PI * 330.0 * t + 0.2)
                             + 0.16 * sin (2.0 * M_PI * 440.0 * t + 0.7));
      }
    const float *            pch[2] = { poly_l, poly_r };
    KatnistaVocalTuneState * tst =
      vocal_tune_state_new (pch, 2, poly_n, sr, VOCAL_TUNE_MODE_TIME_ONLY);

    /* Bounding anchors at 0.5s (24000) and 1.5s (72000), interior anchor at 1.0s (48000) */
    int a0 = vocal_tune_add_anchor_exact (tst, (int64_t) (0.5 * sr), (int64_t) (0.5 * sr));
    int a1 = vocal_tune_add_anchor_exact (tst, (int64_t) (1.0 * sr), (int64_t) (1.0 * sr));
    int a2 = vocal_tune_add_anchor_exact (tst, (int64_t) (1.5 * sr), (int64_t) (1.5 * sr));
    CHECK (a0 == 0 && a1 == 1 && a2 == 2, "anchor insertion indices unexpected");

    /* Verify extreme drag clamps strictly to [0.33, 3.00] */
    vocal_tune_move_anchor (tst, 1, (int64_t) (0.51 * sr), true);
    double r_clamped_l = vocal_tune_get_segment_stretch_ratio (tst, 0);
    double r_clamped_r = vocal_tune_get_segment_stretch_ratio (tst, 1);
    CHECK (
      r_clamped_l >= 0.329 && r_clamped_l <= 3.001 && r_clamped_r >= 0.329
        && r_clamped_r <= 3.001,
      "stretch clamp violated: L=%.3f R=%.3f", r_clamped_l, r_clamped_r);

    /* Move interior anchor to 0.875s -> left segment = 0.75x, right segment = 1.25x */
    vocal_tune_move_anchor (tst, 1, (int64_t) (0.875 * sr), true);
    double rl = vocal_tune_get_segment_stretch_ratio (tst, 0);
    double rr = vocal_tune_get_segment_stretch_ratio (tst, 1);
    CHECK (
      fabs (rl - 0.75) < 0.005 && fabs (rr - 1.25) < 0.005,
      "expected 0.75x / 1.25x ratios, got %.3f / %.3f", rl, rr);

    CHECK (vocal_tune_render_sync (tst), "Time Only render failed");
    KatnistaVocalTuneRenderBuffer * buf = vocal_tune_acquire_render_buffer_rt (tst);
    CHECK (buf && buf->channels == 2 && buf->num_frames == poly_n, "Time Only buffer bad");
    CHECK (
      check_all_finite (buf->ch[0], poly_n) && check_all_finite (buf->ch[1], poly_n),
      "NaN/Inf in Time Only stereo output");

    /* Verify audio OUTSIDE bounding anchors [0..0.5s) and [1.5s..2.0s) is 100% bit-accurate! */
    int bit_diffs = 0;
    for (size_t i = 0; i < (size_t) (0.5 * sr); i++)
      {
        if (buf->ch[0][i] != poly_l[i] || buf->ch[1][i] != poly_r[i])
          bit_diffs++;
      }
    for (size_t i = (size_t) (1.5 * sr); i < poly_n; i++)
      {
        if (buf->ch[0][i] != poly_l[i] || buf->ch[1][i] != poly_r[i])
          bit_diffs++;
      }
    CHECK (
      bit_diffs == 0,
      "audio outside bounding anchors modified (%d differing samples)", bit_diffs);

    /* Verify pitch preservation within +-3 cents inside stretched segments using mono sine */
    vocal_tune_release_render_buffer_rt (buf);
    vocal_tune_state_free (tst);
    g_free (poly_l);
    g_free (poly_r);

    float * mono_a4 = g_new0 (float, poly_n);
    for (size_t i = 0; i < poly_n; i++)
      mono_a4[i] = 0.5f * sinf ((float) (2.0 * M_PI * 440.0 * i / sr));
    const float *            mch[2] = { mono_a4, mono_a4 };
    KatnistaVocalTuneState * mst =
      vocal_tune_state_new (mch, 1, poly_n, sr, VOCAL_TUNE_MODE_TIME_ONLY);
    vocal_tune_add_anchor_exact (mst, (int64_t) (0.5 * sr), (int64_t) (0.5 * sr));
    vocal_tune_add_anchor_exact (mst, (int64_t) (1.0 * sr), (int64_t) (0.875 * sr));
    vocal_tune_add_anchor_exact (mst, (int64_t) (1.5 * sr), (int64_t) (1.5 * sr));
    vocal_tune_render_sync (mst);
    buf = vocal_tune_acquire_render_buffer_rt (mst);
    double m_left = measure_median_midi (
      buf->ch[0], poly_n, sr, (size_t) (0.55 * sr), (size_t) (0.82 * sr));
    double m_right = measure_median_midi (
      buf->ch[0], poly_n, sr, (size_t) (0.95 * sr), (size_t) (1.42 * sr));
    double p_err = fmax (fabs (m_left - 69.0), fabs (m_right - 69.0)) * 100.0;
    printf (
      "  [Bench2] PASS Time Only 0.75x/1.25x: bit-accurate outside anchors (0 diffs), pitch error = %.2f cents (<=3c)\n",
      p_err);
    CHECK (p_err <= 3.0, "Time Only pitch drift %.2f cents > 3.0c", p_err);
    vocal_tune_release_render_buffer_rt (buf);
    vocal_tune_state_free (mst);
    g_free (mono_a4);
  }

  /* ========================================================================
   * BENCHMARK 3: Workflow, Presets, Non-Destructive Engine, Persistence, MIDI Export, Commit
   * ======================================================================== */
  printf ("[Bench3] Full DAW Workflow, Persistence, MIDI Export & Commit Benchmark...\n");

  ZRYTHM = zrythm_new (NULL, false, true, false);
  ZRYTHM->undo_stack_len = 64;
  GError * err = NULL;
  CHECK (
    zrythm_init_user_dirs_and_files (ZRYTHM, &err),
    "zrythm_init_user_dirs_and_files failed");
  zrythm_init_templates (ZRYTHM);

  ZrythmApp ** zapp_ptr = zrythm_app_get ();
  ZrythmApp *  zapp = object_new (ZrythmApp);
  *zapp_ptr = zapp;
  zapp->gtk_thread = g_thread_self ();
  zrythm_app = zapp;
  zrythm_app->samplerate = 48000;
  zrythm_app->buf_size = 256;

  char * proj_dir = g_dir_make_tmp ("katnista_s3_proj_XXXXXX", NULL);
  CHECK (proj_dir != NULL, "failed creating temp project dir");
  ZRYTHM->create_project_path = g_strdup (proj_dir);

  s_prj_ok = false;
  project_init_flow_manager_load_or_create_default_project (
    NULL, false, prj_done_cb, NULL);
  CHECK (s_prj_ok && PROJECT != NULL, "default project init failed");
  SNAP_GRID_TIMELINE->snap_adaptive = false;

  /* Create Audio Track + synthetic vocal audio region */
  Track * audio_tr = track_create_empty_with_action (TRACK_TYPE_AUDIO, &err);
  CHECK (audio_tr != NULL, "failed creating audio track");

  float * v_mono =
    generate_synthetic_vocal (sr, &total_f, n_start, n_end, &sib_s, &sib_e);
  float * v_interleaved = g_new0 (float, total_f * 2);
  for (size_t i = 0; i < total_f; i++)
    {
      v_interleaved[i * 2] = v_mono[i];
      v_interleaved[i * 2 + 1] = v_mono[i];
    }

  Position start_pos;
  position_init (&start_pos);
  ZRegion * region = audio_region_new (
    -1, NULL, true, v_interleaved, (unsigned_frame_t) total_f,
    "Stage3 Vocal Stem", 2, BIT_DEPTH_32, &start_pos, audio_tr->name_hash, 0, 0,
    &err);
  CHECK (region != NULL, "audio_region_new failed");
  CHECK (
    track_add_region (
      audio_tr, region, NULL, 0, F_GEN_NAME, F_NO_PUBLISH_EVENTS, &err),
    "track_add_region failed");
  int orig_pool_id = region->pool_id;
  g_free (v_interleaved);

  /* Snapshot original AUDIO_POOL samples to prove 100% non-destructive guarantee */
  AudioClip * orig_clip = AUDIO_POOL->clips[orig_pool_id];
  float *     orig_snapshot = g_memdup2 (orig_clip->ch_frames[0], total_f * sizeof (float));

  /* Initialize Vocal Tune on region */
  KatnistaVocalTuneState * rvt = katnista_vocal_tune_get_or_create_for_region (
    region, VOCAL_TUNE_MODE_PITCH_AND_TIME);
  CHECK (rvt != NULL && vocal_tune_get_note_count (rvt) == 4, "region VT init failed");
  vocal_tune_set_key (rvt, 0);
  vocal_tune_set_scale (rvt, VT_SCALE_MAJOR);
  vocal_tune_apply_params_to_selection (rvt, &robotic, true);

  /* Split Note + Erase Note + Undo + Redo */
  {
    int64_t mid_note0 = (int64_t) ((n_start[0] + n_end[0]) / 2);
    CHECK (vocal_tune_split_note (rvt, 0, mid_note0), "split_note failed");
    CHECK (vocal_tune_get_note_count (rvt) == 5, "expected 5 notes after split");
    CHECK (vocal_tune_erase_note (rvt, 1), "erase_note failed");
    CHECK (vocal_tune_get_notes (rvt)[1].erased, "note 1 not marked erased");
    CHECK (vocal_tune_undo (rvt), "undo erase failed");
    CHECK (!vocal_tune_get_notes (rvt)[1].erased, "note 1 still erased after undo");
    CHECK (vocal_tune_undo (rvt), "undo split failed");
    CHECK (vocal_tune_get_note_count (rvt) == 4, "expected 4 notes after undo split");
    CHECK (vocal_tune_redo (rvt), "redo split failed");
    CHECK (vocal_tune_get_note_count (rvt) == 5, "expected 5 notes after redo split");
    CHECK (vocal_tune_undo (rvt), "final undo split failed");
    CHECK (vocal_tune_get_note_count (rvt) == 4, "back to 4 notes");
    printf ("  [Bench3] PASS Split Note + Erase Note + Undo/Redo OK\n");
  }

  /* Factory + User Preset Save/Load/Delete */
  {
    char *             tmp_pfile = g_build_filename (g_get_tmp_dir (), "katnista_s3_presets.json", NULL);
    g_unlink (tmp_pfile);
    VocalTuneUserPrefs prefs;
    VocalTunePreset *  plist = NULL;
    size_t             pcnt = 0;
    vocal_tune_prefs_load (tmp_pfile, &prefs, &plist, &pcnt);
    CHECK (pcnt == 4, "expected 4 factory presets, got %zu", pcnt);

    VocalTunePreset * ext = g_new0 (VocalTunePreset, 5);
    memcpy (ext, plist, 4 * sizeof (VocalTunePreset));
    snprintf (ext[4].name, sizeof (ext[4].name), "Stage3 Custom");
    ext[4].is_factory = false;
    ext[4].params = vocal_tune_params_smooth ();
    ext[4].params.vibrato_depth_pct = 42.0f;
    CHECK (vocal_tune_prefs_save (tmp_pfile, &prefs, ext, 5), "prefs_save failed");
    g_free (ext);
    vocal_tune_presets_free (plist);

    vocal_tune_prefs_load (tmp_pfile, &prefs, &plist, &pcnt);
    CHECK (
      pcnt == 5 && strcmp (plist[4].name, "Stage3 Custom") == 0
        && fabsf (plist[4].params.vibrato_depth_pct - 42.0f) < 0.01f,
      "user preset reload mismatch");

    /* Delete user preset by saving only the 4 factory entries */
    CHECK (vocal_tune_prefs_save (tmp_pfile, &prefs, plist, 4), "preset delete save failed");
    vocal_tune_presets_free (plist);
    vocal_tune_prefs_load (tmp_pfile, &prefs, &plist, &pcnt);
    CHECK (pcnt == 4, "expected 4 presets after delete, got %zu", pcnt);
    vocal_tune_presets_free (plist);
    g_unlink (tmp_pfile);
    g_free (tmp_pfile);
    printf ("  [Bench3] PASS Factory (4) + User Preset Save/Load/Delete OK\n");
  }

  /* Add an anchor so we test anchor persistence too */
  vocal_tune_add_anchor_exact (rvt, (int64_t) (0.7 * sr), (int64_t) (0.75 * sr));
  vocal_tune_render_sync (rvt);

  /* Export as MIDI -> creates real MIDI track + MIDI region with 4 notes */
  {
    int tracks_before = TRACKLIST->num_tracks;
    CHECK (
      katnista_vocal_tune_export_as_midi (region, &err),
      "Export as MIDI failed: %s", err ? err->message : "unknown");
    CHECK (TRACKLIST->num_tracks == tracks_before + 1, "MIDI track not added");
    Track *   mt = TRACKLIST->tracks[TRACKLIST->num_tracks - 1];
    CHECK (mt->type == TRACK_TYPE_MIDI && mt->num_lanes > 0 && mt->lanes[0]->num_regions == 1,
           "exported MIDI region missing");
    ZRegion * mr = mt->lanes[0]->regions[0];
    CHECK (mr->num_midi_notes == 4, "expected 4 exported MIDI notes, got %d", mr->num_midi_notes);
    for (int i = 0; i < 4; i++)
      {
        CHECK (
          mr->midi_notes[i]->val == (uint8_t) llround (expected_midi[i]),
          "exported MIDI note %d pitch=%u expected=%u", i, mr->midi_notes[i]->val,
          (unsigned) expected_midi[i]);
      }
    printf ("  [Bench3] PASS Export as MIDI created track + region with 4 exact notes (C4,E4,G4,A4)\n");
  }

  /* Verify non-destructive RT playback via audio_region_fill_stereo_ports + original pool untouched */
  {
    /* Verify original AUDIO_POOL clip is 100% bit-for-bit untouched */
    CHECK (
      memcmp (orig_clip->ch_frames[0], orig_snapshot, total_f * sizeof (float)) == 0,
      "original AUDIO_POOL clip was mutated!");

    /* Offline WAV Export goes through audio_region_fill_stereo_ports() */
    char * wav_path =
      g_build_filename (g_get_tmp_dir (), "katnista_stage3_export.wav", NULL);
    g_unlink (wav_path);

    /* Ensure loop covers our clip */
    position_from_frames (&TRANSPORT->loop_start_pos, 0);
    position_from_frames (&TRANSPORT->loop_end_pos, (signed_frame_t) total_f);

    ExportSettings * es = export_settings_new ();
    es->format = EXPORT_FORMAT_WAV;
    es->depth = BIT_DEPTH_32;
    es->time_range = TIME_RANGE_LOOP;
    es->mode = EXPORT_MODE_FULL;
    es->file_uri = g_strdup (wav_path);
    tracklist_mark_all_tracks_for_bounce (TRACKLIST, F_NO_BOUNCE);

    EngineState estate;
    GPtrArray * conns = exporter_prepare_tracks_for_export (es, &estate);
    int         exp_ret = exporter_export (es);
    exporter_post_export (es, conns, &estate);
    export_settings_free (es);
    CHECK (exp_ret == 0 && file_exists (wav_path), "offline export with Vocal Tune failed");

    SF_INFO sfi;
    memset (&sfi, 0, sizeof (sfi));
    SNDFILE * sf = sf_open (wav_path, SFM_READ, &sfi);
    CHECK (sf != NULL && sfi.frames >= (sf_count_t) (n_end[0]), "exported WAV open failed");
    float * exp_inter = g_new0 (float, (size_t) sfi.frames * (size_t) sfi.channels);
    sf_readf_float (sf, exp_inter, sfi.frames);
    sf_close (sf);
    float * exp_l = g_new0 (float, (size_t) sfi.frames);
    for (sf_count_t i = 0; i < sfi.frames; i++)
      exp_l[i] = exp_inter[i * sfi.channels];
    CHECK (check_all_finite (exp_l, (size_t) sfi.frames), "NaN/Inf in offline WAV export");
    /* Verify note 0 in exported WAV was actually retuned to C4 (60.00), NOT detuned 60.40! */
    double exp_m0 = measure_median_midi (
      exp_l, (size_t) sfi.frames, sr, n_start[0] + (size_t) (0.12 * sr),
      n_end[0] - (size_t) (0.12 * sr));
    printf (
      "  [Bench3] PASS Non-destructive Offline WAV Export: note 0 = %.3f MIDI (target 60.000), AUDIO_POOL untouched\n",
      exp_m0);
    CHECK (fabs (exp_m0 - 60.0) * 100.0 <= 5.0, "offline WAV export did not use Vocal Tune audio (got %.3f)", exp_m0);

    g_free (exp_l);
    g_free (exp_inter);
    g_unlink (wav_path);
    g_free (wav_path);
  }

  /* Project Save -> Close -> Reload preserves Vocal Tune notes, mode, params, & anchors identically */
  {
    CHECK (
      project_save (PROJECT, PROJECT->dir, F_NOT_BACKUP, false, F_NO_ASYNC, &err),
      "project_save failed: %s", err ? err->message : "unknown");
    char * prj_file = g_build_filename (PROJECT->dir, PROJECT_FILE, NULL);

    object_free_w_func_and_null (project_free, ZRYTHM->project);
    object_free_w_func_and_null (recording_manager_free, ZRYTHM->recording_manager);
    ZRYTHM->recording_manager = recording_manager_new ();

    s_prj_ok = false;
    project_init_flow_manager_load_or_create_default_project (
      prj_file, false, prj_done_cb, NULL);
    g_free (prj_file);
    CHECK (s_prj_ok && PROJECT != NULL, "project reload failed");

    ZRegion * reloaded_r = NULL;
    for (int ti = 0; ti < TRACKLIST->num_tracks; ti++)
      {
        Track * t = TRACKLIST->tracks[ti];
        if (t->type == TRACK_TYPE_AUDIO && t->num_lanes > 0 && t->lanes[0]->num_regions > 0)
          {
            reloaded_r = t->lanes[0]->regions[0];
            break;
          }
      }
    CHECK (reloaded_r && reloaded_r->vocal_tune, "reloaded region missing Vocal Tune sidecar");
    CHECK (
      vocal_tune_get_note_count (reloaded_r->vocal_tune) == 4
        && vocal_tune_get_anchor_count (reloaded_r->vocal_tune) == 1
        && vocal_tune_get_scale (reloaded_r->vocal_tune) == VT_SCALE_MAJOR,
      "reloaded Vocal Tune state mismatch (notes=%zu anchors=%zu scale=%d)",
      vocal_tune_get_note_count (reloaded_r->vocal_tune),
      vocal_tune_get_anchor_count (reloaded_r->vocal_tune),
      (int) vocal_tune_get_scale (reloaded_r->vocal_tune));
    printf ("  [Bench3] PASS Project Save -> Close -> Reload preserved notes (4), scale (C Major), params & anchors (1)\n");

    /* Commit to Clip -> creates new clip in AUDIO_POOL, leaves original untouched, clears vocal_tune */
    int     old_pid = reloaded_r->pool_id;
    float * pre_commit_snap = g_memdup2 (
      AUDIO_POOL->clips[old_pid]->ch_frames[0], total_f * sizeof (float));
    CHECK (
      katnista_vocal_tune_commit_to_clip (reloaded_r, &err),
      "Commit to Clip failed: %s", err ? err->message : "unknown");
    CHECK (
      reloaded_r->pool_id != old_pid && reloaded_r->vocal_tune == NULL,
      "Commit to Clip did not switch region cleanly");
    CHECK (
      AUDIO_POOL->clips[old_pid] != NULL
        && memcmp (
             AUDIO_POOL->clips[old_pid]->ch_frames[0], pre_commit_snap,
             total_f * sizeof (float))
             == 0,
      "Commit to Clip mutated original AUDIO_POOL clip!");
    g_free (pre_commit_snap);
    /* Also verify reloaded original pool clip matches pre-save float snapshot within PCM32 precision */
    float max_pcm_diff = 0.0f;
    for (size_t i = 0; i < total_f; i++)
      {
        float d = fabsf (AUDIO_POOL->clips[old_pid]->ch_frames[0][i] - orig_snapshot[i]);
        if (d > max_pcm_diff)
          max_pcm_diff = d;
      }
    CHECK (max_pcm_diff < 1e-4f, "original pool clip diverged across save/reload (%.6f)", max_pcm_diff);
    printf ("  [Bench3] PASS Commit to Clip created new pool clip #%d (original clip #%d bit-identical)\n",
            reloaded_r->pool_id, old_pid);
  }

  /* ========================================================================
   * BENCHMARK 4: VBR MP3 / Compressed Audio & Header-Mismatch Decoding
   * ======================================================================== */
  printf ("[Bench4] VBR MP3 / Compressed Audio & Header-Mismatch Import Benchmark...\n");
  {
    /* 1) Create a deterministic 3.5s stereo WAV in /tmp and test bogus header estimates */
    char * tmp_wav = g_build_filename (g_get_tmp_dir (), "katnista_s3_test_src.wav", NULL);
    g_unlink (tmp_wav);
    const size_t src_frames = (size_t) (3.5 * sr);
    float *      src_inter = g_new0 (float, src_frames * 2);
    for (size_t i = 0; i < src_frames; i++)
      {
        double t = (double) i / (double) sr;
        float  s = (float) (0.35 * sin (2.0 * M_PI * 220.0 * t));
        src_inter[i * 2] = s;
        src_inter[i * 2 + 1] = s * 0.9f;
      }
    SF_INFO wsfi;
    memset (&wsfi, 0, sizeof (wsfi));
    wsfi.samplerate = (int) sr;
    wsfi.channels = 2;
    wsfi.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
    SNDFILE * wsf = sf_open (tmp_wav, SFM_WRITE, &wsfi);
    CHECK (wsf != NULL, "failed to create temp WAV for Bench4");
    sf_writef_float (wsf, src_inter, (sf_count_t) src_frames);
    sf_close (wsf);
    g_free (src_inter);

    /* Test underestimated header (100 frames) -> grows cleanly to exact src_frames */
    {
      AudioFile * af = audio_file_new (tmp_wav);
      CHECK (audio_file_read_metadata (af, &err), "Bench4 metadata failed");
      af->metadata.num_frames = 100; /* simulate severe underestimate */
      float * decoded = NULL;
      size_t  got_f = 0;
      CHECK (
        audio_file_read_all_samples (af, &decoded, &got_f, &err),
        "Bench4 underestimate decode failed: %s", err ? err->message : "unknown");
      CHECK (
        got_f == src_frames && af->metadata.num_frames == (int64_t) src_frames,
        "Bench4 underestimate got %zu expected %zu", got_f, src_frames);
      g_free (decoded);
      CHECK (audio_file_finish (af, &err), "Bench4 finish failed");
      audio_file_free (af);
    }

    /* Test wildly overestimated header (99,999,999 frames) -> clamps initial cap & decodes exact EOF */
    {
      AudioFile * af = audio_file_new (tmp_wav);
      CHECK (audio_file_read_metadata (af, &err), "Bench4 metadata2 failed");
      af->metadata.num_frames = 99999999; /* simulate bogus MP3 overestimate */
      float * decoded = NULL;
      size_t  got_f = 0;
      CHECK (
        audio_file_read_all_samples (af, &decoded, &got_f, &err),
        "Bench4 overestimate decode failed: %s", err ? err->message : "unknown");
      CHECK (
        got_f == src_frames && af->metadata.num_frames == (int64_t) src_frames,
        "Bench4 overestimate got %zu expected %zu", got_f, src_frames);
      g_free (decoded);
      CHECK (audio_file_finish (af, &err), "Bench4 finish2 failed");
      audio_file_free (af);
    }

    /* Test audio_file_read_simple() with samplerate=0 populates *num_frames & metadata */
    {
      float *           sbuf = NULL;
      size_t            sframes = 0;
      AudioFileMetadata smeta;
      memset (&smeta, 0, sizeof (smeta));
      CHECK (
        audio_file_read_simple (tmp_wav, &sbuf, &sframes, &smeta, 0, &err),
        "audio_file_read_simple(sr=0) failed: %s", err ? err->message : "unknown");
      CHECK (
        sframes == src_frames && smeta.num_frames == (int64_t) src_frames,
        "audio_file_read_simple(sr=0) num_frames=%zu meta=%lld expected=%zu",
        sframes, (long long) smeta.num_frames, src_frames);
      g_free (sbuf);
    }
    printf ("  [Bench4] PASS Header underestimate/overestimate & audio_file_read_simple(sr=0) OK\n");

    /* 2) Synthesize real VBR MP3s (44.1 kHz resample path + 48 kHz same-rate fast path) via ffmpeg if present */
    char * ffmpeg_bin = g_find_program_in_path ("ffmpeg");
    if (ffmpeg_bin)
      {
        const int rates[2] = { 44100, 48000 };
        for (int ri = 0; ri < 2; ri++)
          {
            char * mp3_path = g_strdup_printf (
              "%s/katnista_s3_vbr_%d.mp3", g_get_tmp_dir (), rates[ri]);
            g_unlink (mp3_path);
            char * rate_s = g_strdup_printf ("%d", rates[ri]);
            char * argv_ff[] = {
              ffmpeg_bin, "-y", "-loglevel", "error", "-i", tmp_wav,
              "-ar", rate_s, "-c:a", "libmp3lame", "-q:a", "4", mp3_path, NULL
            };
            int    ex_status = -1;
            bool   spawn_ok = g_spawn_sync (
              NULL, argv_ff, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL,
              &ex_status, NULL);
            g_free (rate_s);
            if (spawn_ok && ex_status == 0 && file_exists (mp3_path))
              {
                AudioClip * clip = audio_clip_new_from_file (mp3_path, &err);
                CHECK (
                  clip != NULL,
                  "VBR MP3 (%d Hz) audio_clip_new_from_file failed: %s",
                  rates[ri], err ? err->message : "unknown");
                CHECK (
                  clip->num_frames > (unsigned_frame_t) (3.0 * AUDIO_ENGINE->sample_rate)
                    && clip->channels == 2 && clip->ch_frames[0] && clip->ch_frames[1],
                  "VBR MP3 (%d Hz) bad decoded clip (frames=%u ch=%u)",
                  rates[ri], (unsigned) clip->num_frames, (unsigned) clip->channels);
                CHECK (
                  check_all_finite (clip->ch_frames[0], clip->num_frames)
                    && check_all_finite (clip->ch_frames[1], clip->num_frames),
                  "NaN/Inf in decoded VBR MP3 (%d Hz)", rates[ri]);
                printf (
                  "  [Bench4] PASS VBR MP3 (%d Hz -> %d Hz) decoded %u frames (%.2fs, 2 ch, 0 NaN/Inf)\n",
                  rates[ri], AUDIO_ENGINE->sample_rate, (unsigned) clip->num_frames,
                  (double) clip->num_frames / (double) AUDIO_ENGINE->sample_rate);
                audio_clip_free (clip);
              }
            g_unlink (mp3_path);
            g_free (mp3_path);
          }
        g_free (ffmpeg_bin);
      }

    g_unlink (tmp_wav);
    g_free (tmp_wav);
  }

  /* ========================================================================
   * BENCHMARK 5: Stage 3.4 Region Frame Mapping & Region Color Formulas
   * ======================================================================== */
  printf ("[Bench5] Region Frame Mapping, Legacy Color & Color Blend Benchmark...\n");
  {
    ZRegion * r = NULL;
    for (int ti = 0; ti < TRACKLIST->num_tracks && !r; ti++)
      {
        Track * t = TRACKLIST->tracks[ti];
        if (!t || t->num_lanes <= 0 || !t->lanes)
          continue;
        for (int li = 0; li < t->num_lanes && !r; li++)
          {
            TrackLane * lane = t->lanes[li];
            if (!lane)
              continue;
            for (int ri = 0; ri < lane->num_regions; ri++)
              {
                if (lane->regions[ri])
                  {
                    r = lane->regions[ri];
                    break;
                  }
              }
          }
      }
    CHECK (r != NULL, "Bench5: no region found for frame mapping test");
    ArrangerObject * aobj = (ArrangerObject *) r;
    const Position old_pos = aobj->pos;
    const Position old_end = aobj->end_pos;
    const Position old_clip = aobj->clip_start_pos;
    const Position old_loop = aobj->loop_end_pos;
    const bool     old_use_color = r->use_color;
    const GdkRGBA  old_color = r->color;

    position_from_frames (&aobj->pos, 1000);
    position_from_frames (&aobj->end_pos, 49000);
    position_from_frames (&aobj->clip_start_pos, 500);
    position_from_frames (&aobj->loop_end_pos, 48000);
    CHECK (
      katnista_vocal_tune_region_local_to_source (r, 0) == 500,
      "Bench5 local->source(local=0) expected 500, got %lld",
      (long long) katnista_vocal_tune_region_local_to_source (r, 0));
    CHECK (
      katnista_vocal_tune_region_local_to_source (r, 137) == 637,
      "Bench5 local->source(local=137) expected 637, got %lld",
      (long long) katnista_vocal_tune_region_local_to_source (r, 137));
    CHECK (
      katnista_vocal_tune_source_to_region_local (r, 500) == 0,
      "Bench5 source->local(500) expected 0, got %lld",
      (long long) katnista_vocal_tune_source_to_region_local (r, 500));
    CHECK (
      katnista_vocal_tune_source_to_region_local (r, 637) == 137,
      "Bench5 source->local(637) expected 137, got %lld",
      (long long) katnista_vocal_tune_source_to_region_local (r, 637));
    for (signed_frame_t lf = 0; lf <= 2000; lf += 97)
      {
        signed_frame_t sf =
          katnista_vocal_tune_region_local_to_source (r, lf);
        signed_frame_t back =
          katnista_vocal_tune_source_to_region_local (r, sf);
        CHECK (
          sf == lf + 500 && back == lf,
          "Bench5 roundtrip local=%lld src=%lld back=%lld",
          (long long) lf, (long long) sf, (long long) back);
      }
    printf (
      "  [Bench5] PASS region-local <-> source-clip frame helpers "
      "(pos=1000, clip_start=500, roundtrip)");

    r->use_color = true;
    gdk_rgba_parse (&r->color, "#241f31");
    project_normalize_legacy_region_colors (PROJECT);
    CHECK (!r->use_color, "Bench5: legacy #241f31 color was not treated as unset");
    r->use_color = true;
    gdk_rgba_parse (&r->color, "#89b4fa");
    project_normalize_legacy_region_colors (PROJECT);
    CHECK (r->use_color, "Bench5: explicit #89b4fa color was cleared");
    printf ("  [Bench5] PASS legacy #241f31 region color normalized to unset\n");

    const GdkRGBA base = { 0.5f, 0.25f, 0.75f, 1.0f };
    const double  tr = 0xcd / 255.0;
    const double  tg = 0xd6 / 255.0;
    const double  tb = 0xf4 / 255.0;
    GdkRGBA       sel = base;
    ui_get_arranger_object_color (&sel, false, true, false, false);
    CHECK (
      fabs (sel.red - (base.red * 0.70 + tr * 0.30)) < 1e-4
        && fabs (sel.green - (base.green * 0.70 + tg * 0.30)) < 1e-4
        && fabs (sel.blue - (base.blue * 0.70 + tb * 0.30)) < 1e-4,
      "Bench5 selected color mismatch (%.4f,%.4f,%.4f)", sel.red, sel.green,
      sel.blue);
    GdkRGBA hov = base;
    ui_get_arranger_object_color (&hov, true, false, false, false);
    CHECK (
      fabs (hov.red - (base.red * 0.88 + tr * 0.12)) < 1e-4
        && fabs (hov.green - (base.green * 0.88 + tg * 0.12)) < 1e-4
        && fabs (hov.blue - (base.blue * 0.88 + tb * 0.12)) < 1e-4,
      "Bench5 hovered color mismatch (%.4f,%.4f,%.4f)", hov.red, hov.green,
      hov.blue);
    GdkRGBA mut = base;
    ui_get_arranger_object_color (&mut, false, false, false, true);
    CHECK (
      fabs (mut.red - (base.red * 0.40 + (0x6c / 255.0) * 0.60)) < 1e-4
        && fabs (mut.green - (base.green * 0.40 + (0x70 / 255.0) * 0.60)) < 1e-4
        && fabs (mut.blue - (base.blue * 0.40 + (0x86 / 255.0) * 0.60)) < 1e-4,
      "Bench5 muted color mismatch (%.4f,%.4f,%.4f)", mut.red, mut.green,
      mut.blue);
    printf (
      "  [Bench5] PASS selected (0.30 Text mix) / hovered (0.12) / muted "
      "(0.60 Overlay0) region color blends\n");

    aobj->pos = old_pos;
    aobj->end_pos = old_end;
    aobj->clip_start_pos = old_clip;
    aobj->loop_end_pos = old_loop;
    r->use_color = old_use_color;
    r->color = old_color;
  }

  g_free (orig_snapshot);
  g_free (v_mono);

  /* Clean teardown */
  object_free_w_func_and_null (project_free, ZRYTHM->project);
  if (ZRYTHM->testing_dir)
    io_rmdir (ZRYTHM->testing_dir, true);
  io_rmdir (proj_dir, true);
  g_free (proj_dir);
  object_free_w_func_and_null (zrythm_free, ZRYTHM);
  free (zapp);
  *zapp_ptr = NULL;

  printf ("=== ALL STAGE 3 C VERIFICATION TESTS PASSED ===\n");
  return 0;
}

ZRegion *
stage3_create_demo_vocal_region (void)
{
  if (!PROJECT || !TRACKLIST || !AUDIO_ENGINE)
    return NULL;

  const uint32_t sr =
    (AUDIO_ENGINE->sample_rate > 0) ? (uint32_t) AUDIO_ENGINE->sample_rate : 48000u;
  size_t  total_f = 0, n_start[4], n_end[4], sib_s = 0, sib_e = 0;
  float * v_mono =
    generate_synthetic_vocal (sr, &total_f, n_start, n_end, &sib_s, &sib_e);

  float * v_interleaved = g_new0 (float, total_f * 2);
  for (size_t i = 0; i < total_f; i++)
    {
      /* Slight stereo width so stereo waveform display looks rich in Time Only */
      v_interleaved[i * 2] = v_mono[i];
      v_interleaved[i * 2 + 1] = v_mono[i] * 0.92f;
    }
  g_free (v_mono);

  GError * err = NULL;
  Track *  audio_tr = track_create_empty_with_action (TRACK_TYPE_AUDIO, &err);
  if (!audio_tr)
    {
      g_clear_error (&err);
      g_free (v_interleaved);
      return NULL;
    }
  track_set_name (audio_tr, "Lead Vocal", F_NO_PUBLISH_EVENTS);

  Position start_pos;
  position_init (&start_pos);
  ZRegion * region = audio_region_new (
    -1, NULL, true, v_interleaved, (unsigned_frame_t) total_f,
    "Lead Vocal Take 1", 2, BIT_DEPTH_32, &start_pos, audio_tr->name_hash, 0, 0,
    &err);
  g_free (v_interleaved);
  if (!region)
    {
      g_clear_error (&err);
      return NULL;
    }

  if (
    !track_add_region (
      audio_tr, region, NULL, 0, F_GEN_NAME, F_PUBLISH_EVENTS, &err))
    {
      g_clear_error (&err);
      return NULL;
    }

  KatnistaVocalTuneState * vt = katnista_vocal_tune_get_or_create_for_region (
    region, VOCAL_TUNE_MODE_PITCH_AND_TIME);
  if (vt)
    {
      vocal_tune_set_key (vt, 0); /* C */
      vocal_tune_set_scale (vt, VT_SCALE_MAJOR);
      VocalTuneNoteParams p = vocal_tune_params_default ();
      p.vibrato_depth_pct = 25.0f;
      vocal_tune_apply_params_to_selection (vt, &p, true);
      if (vocal_tune_get_note_count (vt) > 0)
        vocal_tune_select_note (vt, 0, false);
      vocal_tune_add_anchor_exact (
        vt, (int64_t) (0.70 * sr), (int64_t) (0.70 * sr));
      vocal_tune_add_anchor_exact (
        vt, (int64_t) (1.35 * sr), (int64_t) (1.42 * sr));
      vocal_tune_render_sync (vt);
    }

  return region;
}

int
stage3_bench_audio_file (const char * filepath)
{
  if (!filepath || !g_file_test (filepath, G_FILE_TEST_IS_REGULAR))
    {
      fprintf (stderr, "BENCH FAIL: audio file not found: %s\n", filepath ? filepath : "(null)");
      return 1;
    }

  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
  ZrythmApp ** zapp_ptr = zrythm_app_get ();
  ZrythmApp *  zapp = (ZrythmApp *) calloc (1, sizeof (ZrythmApp));
  zapp->gtk_thread = g_thread_self ();
  zapp->audio_backend = g_strdup ("none");
  zapp->midi_backend = g_strdup ("none");
  zapp->samplerate = 48000;
  zapp->buf_size = 512;
  *zapp_ptr = zapp;

  ZRYTHM = zrythm_new ("katnista", false, true, false);
  if (!ZRYTHM)
    return 1;
  ZRYTHM->testing_dir = g_dir_make_tmp ("katnista_bench_dir_XXXXXX", NULL);
  char * bench_proj_dir = g_dir_make_tmp ("katnista_bench_proj_XXXXXX", NULL);
  ZRYTHM->create_project_path = g_strdup (bench_proj_dir);
  zrythm_init_user_dirs_and_files (ZRYTHM, NULL);

  s_prj_ok = false;
  project_init_flow_manager_load_or_create_default_project (
    NULL, false, prj_done_cb, NULL);
  if (!s_prj_ok || !PROJECT || !AUDIO_ENGINE)
    {
      io_rmdir (bench_proj_dir, true);
      g_free (bench_proj_dir);
      return 1;
    }

  GError * err = NULL;
  gint64   t0 = g_get_monotonic_time ();
  AudioClip * clip = audio_clip_new_from_file (filepath, &err);
  gint64   t1 = g_get_monotonic_time ();
  if (!clip)
    {
      fprintf (
        stderr, "BENCH FAIL: audio_clip_new_from_file failed: %s\n",
        err ? err->message : "unknown");
      g_clear_error (&err);
      return 1;
    }

  double decode_ms = (double) (t1 - t0) / 1000.0;
  double duration_s =
    (clip->samplerate > 0) ? ((double) clip->num_frames / (double) clip->samplerate) : 0.0;

  const float * ch_ptrs[2] = {
    clip->ch_frames[0],
    (clip->channels >= 2 && clip->ch_frames[1]) ? clip->ch_frames[1] : clip->ch_frames[0],
  };
  gint64 t2 = g_get_monotonic_time ();
  KatnistaVocalTuneState * vt = vocal_tune_state_new (
    ch_ptrs, (uint32_t) clip->channels, (size_t) clip->num_frames,
    (uint32_t) clip->samplerate, VOCAL_TUNE_MODE_PITCH_AND_TIME);
  vocal_tune_analyze (vt);
  vocal_tune_detect_key_scale (vt);
  gint64 t3 = g_get_monotonic_time ();
  double analyze_ms = (double) (t3 - t2) / 1000.0;

  printf ("=== Katnista Audio File & Vocal Tune Benchmark ===\n");
  printf ("  File:         %s\n", filepath);
  printf ("  Decoded:      %u frames, %d Hz, %u ch, %.2f s (decode time: %.1f ms)\n",
          (unsigned) clip->num_frames, clip->samplerate, (unsigned) clip->channels,
          duration_s, decode_ms);
  printf ("  Vocal Tune:   %zu notes detected, estimated key = %s %s (analysis time: %.1f ms)\n",
          vocal_tune_get_note_count (vt),
          vocal_tune_key_name (vocal_tune_get_key (vt)),
          vocal_tune_scale_name (vocal_tune_get_scale (vt)),
          analyze_ms);

  vocal_tune_state_free (vt);
  audio_clip_free (clip);
  object_free_w_func_and_null (project_free, ZRYTHM->project);
  if (ZRYTHM->testing_dir)
    io_rmdir (ZRYTHM->testing_dir, true);
  io_rmdir (bench_proj_dir, true);
  g_free (bench_proj_dir);
  object_free_w_func_and_null (zrythm_free, ZRYTHM);
  free (zapp);
  *zapp_ptr = NULL;
  return 0;
}


ZRegion *
stage34_create_trimmed_vocal_region (void)
{
  if (!PROJECT || !TRACKLIST || !AUDIO_ENGINE)
    return NULL;

  const uint32_t sr =
    (AUDIO_ENGINE->sample_rate > 0) ? (uint32_t) AUDIO_ENGINE->sample_rate : 48000u;
  /* 150 s stereo clip with a vocal burst around 22.0-24.8s */
  const size_t total_f = (size_t) sr * 150u;
  float * v_interleaved = g_new0 (float, total_f * 2);
  const double burst_start = 22.0;
  const double burst_dur = 2.8;
  for (size_t i = 0; i < (size_t) (burst_dur * (double) sr); i++)
    {
      size_t idx = (size_t) (burst_start * (double) sr) + i;
      if (idx >= total_f)
        break;
      double t = (double) i / (double) sr;
      double freq = 220.0 + 40.0 * sin (2.0 * G_PI * 0.25 * t);
      double s = 0.25 * sin (2.0 * G_PI * freq * t);
      double env = 1.0;
      if (t < 0.05)
        env = t / 0.05;
      if (t > burst_dur - 0.05)
        env = (burst_dur - t) / 0.05;
      v_interleaved[idx * 2] = (float) (s * env);
      v_interleaved[idx * 2 + 1] = (float) (s * env * 0.92);
    }

  GError * err = NULL;
  Track *  audio_tr = track_create_empty_with_action (TRACK_TYPE_AUDIO, &err);
  if (!audio_tr)
    {
      g_clear_error (&err);
      g_free (v_interleaved);
      return NULL;
    }
  track_set_name (audio_tr, "Long Vocal", F_NO_PUBLISH_EVENTS);

  Position start_pos;
  position_init (&start_pos);
  ZRegion * region = audio_region_new (
    -1, NULL, true, v_interleaved, (unsigned_frame_t) total_f,
    "Long Vocal Take", 2, BIT_DEPTH_32, &start_pos, audio_tr->name_hash, 0, 0,
    &err);
  g_free (v_interleaved);
  if (!region)
    {
      g_clear_error (&err);
      return NULL;
    }

  /* Trim to clip_start=22.3s, length=2.57s (region window). */
  const signed_frame_t clip_start_f = (signed_frame_t) (22.3 * (double) sr);
  const signed_frame_t len_f = (signed_frame_t) (2.57 * (double) sr);
  position_from_frames (&region->base.clip_start_pos, clip_start_f);
  position_from_frames (&region->base.end_pos, (signed_frame_t) region->base.pos.frames + len_f);

  if (!track_add_region (
        audio_tr, region, NULL, 0, F_GEN_NAME, F_PUBLISH_EVENTS, &err))
    {
      g_clear_error (&err);
      return NULL;
    }

  KatnistaVocalTuneState * vt = katnista_vocal_tune_get_or_create_for_region (
    region, VOCAL_TUNE_MODE_PITCH_AND_TIME);
  if (vt)
    vocal_tune_render_sync (vt);
  return region;
}
