// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "vt_internal.hpp"

#include <algorithm>
#include <cmath>

namespace katnista::vt
{

void
compute_pitch_curve (
  std::vector<VocalTuneAnalysisFrame> & frames,
  const std::vector<VocalTuneNote> &    notes,
  uint32_t                              sample_rate,
  std::vector<float> *                  out_gain_per_frame,
  std::vector<float> *                  out_formant_corr_per_frame,
  std::vector<float> *                  out_formant_shift_per_frame)
{
  const size_t N = frames.size ();
  if (out_gain_per_frame)
    out_gain_per_frame->assign (N, 1.0f);
  if (out_formant_corr_per_frame)
    out_formant_corr_per_frame->assign (N, 100.0f);
  if (out_formant_shift_per_frame)
    out_formant_shift_per_frame->assign (N, 0.0f);

  if (N == 0 || sample_rate == 0)
    return;

  /* Default: uncorrected original pitch */
  for (size_t i = 0; i < N; ++i)
    {
      frames[i].corrected_midi = frames[i].orig_midi;
    }

  constexpr double kTwoPi = 6.28318530717958647692;
  const double     sr = static_cast<double> (sample_rate);

  for (const auto & note : notes)
    {
      if (note.end_frame <= note.start_frame)
        continue;

      const size_t fi_start = static_cast<size_t> (
        std::max<int64_t> (0, note.start_frame / static_cast<int64_t> (kHopSize)));
      const size_t fi_end = std::min<size_t> (
        N, static_cast<size_t> (
             (note.end_frame + static_cast<int64_t> (kHopSize) - 1)
             / static_cast<int64_t> (kHopSize)));

      const float gain_lin =
        std::pow (10.0f, std::clamp (note.params.volume_db, -40.0f, 12.0f) / 20.0f);

      /* Effective note pitch center:
       * If manually moved, Pitch Quantization is N/A and target_midi is used directly.
       * Otherwise Pitch Quantization interpolates smoothly from avg_orig_midi (0%) to target_midi (100%). */
      const double pq = note.manually_moved
                          ? 1.0
                          : std::clamp (
                              static_cast<double> (note.params.pitch_quantization_pct) / 100.0,
                              0.0, 1.0);
      const double center_midi =
        note.avg_orig_midi + pq * (note.target_midi - note.avg_orig_midi);

      const double amt = std::clamp (
        static_cast<double> (note.params.retune_amount_pct) / 100.0, 0.0, 1.0);
      const double retune_time_ms =
        std::clamp (static_cast<double> (note.params.retune_time_ms), 0.0, 500.0);

      const double vib_depth_pct =
        std::clamp (static_cast<double> (note.params.vibrato_depth_pct), 0.0, 100.0);
      const double vib_rate_hz =
        std::clamp (static_cast<double> (note.params.vibrato_rate_hz), 2.0, 8.0);
      const double vib_pre_ms =
        std::clamp (static_cast<double> (note.params.vibrato_pre_delay_ms), 0.0, 2000.0);
      const double vib_ramp_ms =
        std::clamp (static_cast<double> (note.params.vibrato_rate_delay_ms), 0.0, 2000.0);

      for (size_t fi = fi_start; fi < fi_end; ++fi)
        {
          const int64_t cf = frames[fi].center_frame;
          if (cf < note.start_frame || cf >= note.end_frame)
            continue;

          if (out_gain_per_frame)
            (*out_gain_per_frame)[fi] = gain_lin;
          if (out_formant_corr_per_frame)
            (*out_formant_corr_per_frame)[fi] = note.params.formant_correction_pct;
          if (out_formant_shift_per_frame)
            (*out_formant_shift_per_frame)[fi] = note.params.formant_shift_st;

          /* Erased notes disable pitch correction so original sung pitch plays through */
          if (note.erased || !frames[fi].voiced || frames[fi].orig_midi <= 0.0f)
            {
              frames[fi].corrected_midi = frames[fi].orig_midi;
              continue;
            }

          const double orig = static_cast<double> (frames[fi].orig_midi);
          const double t_note_ms =
            static_cast<double> (cf - note.start_frame) * 1000.0 / sr;

          /* Smooth onset transition over retune_time_ms (0 ms = instant snap) */
          double onset_w = 1.0;
          if (retune_time_ms > 0.1 && t_note_ms < retune_time_ms)
            {
              double u = std::clamp (t_note_ms / retune_time_ms, 0.0, 1.0);
              onset_w = 0.5 - 0.5 * std::cos (3.14159265358979323846 * u);
            }

          /* Blend original pitch fluctuation around center_midi via Retune Amount */
          const double flattened =
            center_midi + (1.0 - amt) * (orig - note.avg_orig_midi);
          double tuned = orig + onset_w * (flattened - orig);

          /* 4-Parameter Artificial Vibrato (Depth, Rate, Pre Delay, Rate Delay) */
          if (vib_depth_pct > 0.01 && t_note_ms > vib_pre_ms)
            {
              const double t_vib_ms = t_note_ms - vib_pre_ms;
              const double t_vib_s = t_vib_ms * 0.001;
              const double ramp_s = vib_ramp_ms * 0.001;

              double depth_ramp = 1.0;
              double phase_cycles = 0.0;
              if (ramp_s > 1e-4)
                {
                  if (t_vib_s < ramp_s)
                    {
                      depth_ramp = t_vib_s / ramp_s;
                      /* Integral of rate_hz * (0.5 + 0.5 * (u / ramp_s)) du from 0 to t_vib_s */
                      phase_cycles =
                        vib_rate_hz * (0.5 * t_vib_s + 0.25 * (t_vib_s * t_vib_s) / ramp_s);
                    }
                  else
                    {
                      depth_ramp = 1.0;
                      double ramp_cycles = vib_rate_hz * (0.75 * ramp_s);
                      phase_cycles = ramp_cycles + vib_rate_hz * (t_vib_s - ramp_s);
                    }
                }
              else
                {
                  phase_cycles = vib_rate_hz * t_vib_s;
                }

              /* 100% depth = +/- 0.75 semitones (+/- 75 cents) musical vibrato */
              const double depth_st = (vib_depth_pct / 100.0) * 0.75 * depth_ramp;
              tuned += depth_st * std::sin (kTwoPi * phase_cycles);
            }

          frames[fi].corrected_midi = static_cast<float> (tuned);
        }
    }
}

} /* namespace katnista::vt */
