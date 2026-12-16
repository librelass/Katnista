// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "vt_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fftw3.h>
#include <limits>
#include <mutex>
#include <numeric>
#include <vector>

namespace katnista::vt
{

namespace
{

std::mutex g_fftw_plan_mtx;

inline double
hz_to_midi (double hz)
{
  if (hz <= 0.0)
    return 0.0;
  return 69.0 + 12.0 * std::log2 (hz / 440.0);
}

/* Beta-prior-like pYIN threshold weights for cmndf threshold bins */
double
pyin_candidate_prob (double cmndf_val)
{
  if (cmndf_val < 0.0)
    cmndf_val = 0.0;
  if (cmndf_val >= 0.85)
    return 1e-4;
  /* Sharply peaked near low aperiodicity (0.0 .. 0.20) */
  double x = cmndf_val / 0.85;
  double p = std::pow (1.0 - x, 4.0);
  return std::clamp (p, 1e-4, 0.999);
}

struct PitchCandidate
{
  double midi = 0.0;
  double cmndf = 1.0;
  double prob = 0.0;
};

} /* anonymous namespace */

uint16_t
scale_mask (int key_pc, VocalTuneScale scale)
{
  int k = ((key_pc % 12) + 12) % 12;
  uint16_t base = 0x0FFF; /* Chromatic */
  switch (scale)
    {
    case VT_SCALE_CHROMATIC:
    case VT_SCALE_SYNC_CHORD_TRACK:
    default:
      base = 0x0FFF;
      break;
    case VT_SCALE_MAJOR:
      /* 0, 2, 4, 5, 7, 9, 11 */
      base = (1u << 0) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 7)
             | (1u << 9) | (1u << 11);
      break;
    case VT_SCALE_MINOR:
      /* Natural minor: 0, 2, 3, 5, 7, 8, 10 */
      base = (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7)
             | (1u << 8) | (1u << 10);
      break;
    case VT_SCALE_HARMONIC_MINOR:
      /* 0, 2, 3, 5, 7, 8, 11 */
      base = (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7)
             | (1u << 8) | (1u << 11);
      break;
    case VT_SCALE_MELODIC_MINOR:
      /* 0, 2, 3, 5, 7, 9, 11 */
      base = (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7)
             | (1u << 9) | (1u << 11);
      break;
    case VT_SCALE_PENTATONIC:
      /* Major pentatonic: 0, 2, 4, 7, 9 */
      base = (1u << 0) | (1u << 2) | (1u << 4) | (1u << 7) | (1u << 9);
      break;
    case VT_SCALE_BLUES:
      /* Blues: 0, 3, 5, 6, 7, 10 */
      base = (1u << 0) | (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7)
             | (1u << 10);
      break;
    }

  uint16_t rotated = 0;
  for (int i = 0; i < 12; ++i)
    {
      if (base & (1u << i))
        rotated |= static_cast<uint16_t> (1u << ((i + k) % 12));
    }
  return rotated;
}

bool
is_pc_in_mask (uint16_t mask, int pc)
{
  int p = ((pc % 12) + 12) % 12;
  return (mask & (1u << p)) != 0;
}

double
quantize_midi_to_mask (double midi, uint16_t mask, VocalTuneSnap snap)
{
  if (snap == VT_SNAP_FREE)
    return midi;

  if (snap == VT_SNAP_CHROMATIC || mask == 0x0FFF || mask == 0)
    return std::round (midi);

  int    nearest = static_cast<int> (std::round (midi));
  double best_note = static_cast<double> (nearest);
  double best_dist = 1e9;
  for (int offset = -6; offset <= 6; ++offset)
    {
      int cand = nearest + offset;
      if (cand < 12 || cand > 115)
        continue;
      if (!is_pc_in_mask (mask, cand))
        continue;
      double dist = std::fabs (midi - static_cast<double> (cand));
      if (dist < best_dist)
        {
          best_dist = dist;
          best_note = static_cast<double> (cand);
        }
    }
  return best_note;
}

void
run_pitch_and_sibilance_analysis (
  const float *                         mono,
  size_t                                num_frames,
  uint32_t                              sample_rate,
  std::vector<VocalTuneAnalysisFrame> & out_frames)
{
  out_frames.clear ();
  if (!mono || num_frames == 0 || sample_rate == 0)
    return;

  const size_t W = kYinWindow;
  const size_t H = kHopSize;
  const size_t halfW = W / 2;
  const size_t n_bins = W / 2 + 1;

  const size_t tau_min = std::max<size_t> (
    2, static_cast<size_t> (std::floor (sample_rate / kMaxFreqHz)));
  const size_t tau_max = std::min<size_t> (
    halfW - 2, static_cast<size_t> (std::ceil (sample_rate / kMinFreqHz)));

  const size_t n_frames_out = (num_frames + H - 1) / H;
  out_frames.resize (n_frames_out);

  /* Allocate FFTW buffers and plans once under lock */
  float *         fft_a = nullptr;
  float *         fft_b = nullptr;
  float *         fft_corr = nullptr;
  fftwf_complex * spec_a = nullptr;
  fftwf_complex * spec_b = nullptr;
  fftwf_complex * spec_c = nullptr;
  fftwf_plan      plan_a = nullptr;
  fftwf_plan      plan_b = nullptr;
  fftwf_plan      plan_inv = nullptr;

  {
    std::lock_guard<std::mutex> lock (g_fftw_plan_mtx);
    fft_a = fftwf_alloc_real (W);
    fft_b = fftwf_alloc_real (W);
    fft_corr = fftwf_alloc_real (W);
    spec_a = fftwf_alloc_complex (n_bins);
    spec_b = fftwf_alloc_complex (n_bins);
    spec_c = fftwf_alloc_complex (n_bins);
    plan_a = fftwf_plan_dft_r2c_1d (
      static_cast<int> (W), fft_a, spec_a, FFTW_ESTIMATE);
    plan_b = fftwf_plan_dft_r2c_1d (
      static_cast<int> (W), fft_b, spec_b, FFTW_ESTIMATE);
    plan_inv = fftwf_plan_dft_c2r_1d (
      static_cast<int> (W), spec_c, fft_corr, FFTW_ESTIMATE);
  }

  /* Per-frame candidate storage for Viterbi HMM smoothing */
  constexpr size_t kMaxCand = 6;
  struct FrameCands
  {
    std::array<PitchCandidate, kMaxCand> cands;
    size_t                               count = 0;
    double                               unvoiced_prob = 1.0;
  };
  std::vector<FrameCands> all_cands (n_frames_out);

  std::vector<double> prefix_sq (W + 1, 0.0);
  std::vector<double> diff (halfW, 0.0);
  std::vector<double> cmndf (halfW, 1.0);
  std::vector<float>  hann (W, 0.0f);
  for (size_t i = 0; i < W; ++i)
    {
      hann[i] =
        0.5f * (1.0f - std::cos (2.0f * 3.14159265358979323846f * i / (W - 1)));
    }

  const size_t hf_bin_start = std::min<size_t> (
    n_bins - 1,
    static_cast<size_t> (std::floor (4500.0 * W / static_cast<double> (sample_rate))));
  const size_t lf_bin_end = std::min<size_t> (
    n_bins - 1,
    static_cast<size_t> (std::ceil (2500.0 * W / static_cast<double> (sample_rate))));

  for (size_t fi = 0; fi < n_frames_out; ++fi)
    {
      const int64_t center = static_cast<int64_t> (fi * H + H / 2);
      /* Center the YIN reference window [0, halfW) symmetrically around `center` */
      const int64_t start = center - static_cast<int64_t> (halfW / 2);

      out_frames[fi].center_frame =
        std::min<int64_t> (center, static_cast<int64_t> (num_frames - 1));
      out_frames[fi].orig_midi = 0.0f;
      out_frames[fi].corrected_midi = 0.0f;
      out_frames[fi].confidence = 0.0f;
      out_frames[fi].voiced = false;
      out_frames[fi].sibilant = false;

      /* Fast-path silent frames BEFORE populating FFT/prefix buffers or running
       * FFTW plans so long vocal stems with silence gaps analyze rapidly. */
      double energy = 0.0;
      size_t zcr_cnt = 0;
      float  prev_s = 0.0f;
      for (size_t j = 0; j < halfW; ++j)
        {
          int64_t idx = start + static_cast<int64_t> (j);
          float   s = 0.0f;
          if (idx >= 0 && static_cast<size_t> (idx) < num_frames)
            {
              s = mono[static_cast<size_t> (idx)];
              if (!std::isfinite (s))
                s = 0.0f;
            }
          energy += static_cast<double> (s) * s;
          if (j > 0 && ((s >= 0.0f) != (prev_s >= 0.0f)))
            zcr_cnt++;
          prev_s = s;
        }

      const double rms = std::sqrt (energy / static_cast<double> (halfW));
      if (rms < 1.5e-4)
        {
          all_cands[fi].count = 0;
          all_cands[fi].unvoiced_prob = 0.999;
          continue;
        }

      const double zcr =
        static_cast<double> (zcr_cnt) / static_cast<double> (halfW);

      prefix_sq[0] = 0.0;
      for (size_t j = 0; j < W; ++j)
        {
          int64_t idx = start + static_cast<int64_t> (j);
          float   s = 0.0f;
          if (idx >= 0 && static_cast<size_t> (idx) < num_frames)
            {
              s = mono[static_cast<size_t> (idx)];
              if (!std::isfinite (s))
                s = 0.0f;
            }
          fft_b[j] = s;
          fft_a[j] = (j < halfW) ? s : 0.0f;
          prefix_sq[j + 1] = prefix_sq[j] + static_cast<double> (s) * s;
        }

      /* FFT-based cross-correlation for YIN + spectral HF/LF ratio for sibilance */
      fftwf_execute (plan_a);
      fftwf_execute (plan_b);

      double hf_energy = 0.0;
      double lf_energy = 0.0;
      double tot_spec = 0.0;
      for (size_t k = 0; k < n_bins; ++k)
        {
          const float ar = spec_a[k][0];
          const float ai = spec_a[k][1];
          const float br = spec_b[k][0];
          const float bi = spec_b[k][1];
          /* conj(A) * B = (ar - i*ai)(br + i*bi) = (ar*br + ai*bi) + i*(ar*bi - ai*br) */
          spec_c[k][0] = ar * br + ai * bi;
          spec_c[k][1] = ar * bi - ai * br;

          double mag2 = static_cast<double> (br) * br + static_cast<double> (bi) * bi;
          tot_spec += mag2;
          if (k >= hf_bin_start)
            hf_energy += mag2;
          if (k >= 1 && k <= lf_bin_end)
            lf_energy += mag2;
        }
      fftwf_execute (plan_inv);

      const double invW = 1.0 / static_cast<double> (W);
      const double ea = prefix_sq[halfW];
      double       running_sum = 0.0;
      cmndf[0] = 1.0;

      for (size_t tau = 1; tau < halfW; ++tau)
        {
          double eb = prefix_sq[tau + halfW] - prefix_sq[tau];
          double r = static_cast<double> (fft_corr[tau]) * invW;
          double d = ea + eb - 2.0 * r;
          if (d < 0.0)
            d = 0.0;
          diff[tau] = d;
          running_sum += d;
          cmndf[tau] = (running_sum > 1e-12) ? (d * static_cast<double> (tau) / running_sum) : 1.0;
        }

      const double hf_ratio = (tot_spec > 1e-12) ? (hf_energy / tot_spec) : 0.0;

      /* Collect local minima in [tau_min, tau_max] */
      std::vector<PitchCandidate> local_mins;
      local_mins.reserve (16);
      double best_cmndf = 1.0;

      for (size_t tau = tau_min; tau <= tau_max; ++tau)
        {
          double v = cmndf[tau];
          if (v < best_cmndf)
            best_cmndf = v;
          if (v < 0.55 && v <= cmndf[tau - 1] && v < cmndf[tau + 1])
            {
              /* Parabolic interpolation for sub-cent precision */
              double y0 = cmndf[tau - 1];
              double y1 = v;
              double y2 = cmndf[tau + 1];
              double denom = (y0 - 2.0 * y1 + y2);
              double delta = 0.0;
              if (std::fabs (denom) > 1e-12)
                {
                  delta = std::clamp (0.5 * (y0 - y2) / denom, -0.5, 0.5);
                }
              double refined_tau = static_cast<double> (tau) + delta;
              double hz = static_cast<double> (sample_rate) / refined_tau;
              if (hz >= kMinFreqHz && hz <= kMaxFreqHz)
                {
                  PitchCandidate pc;
                  pc.midi = hz_to_midi (hz);
                  pc.cmndf = std::max (0.0, y1);
                  pc.prob = pyin_candidate_prob (pc.cmndf);
                  local_mins.push_back (pc);
                }
            }
        }

      /* Sibilance / unvoiced consonant detection */
      const bool is_sib =
        (hf_ratio > 0.42 && (lf_energy < hf_energy * 1.4 || best_cmndf > 0.18))
        || (zcr > 0.20 && best_cmndf > 0.22);
      out_frames[fi].sibilant = is_sib;

      if (is_sib && best_cmndf > 0.25)
        {
          all_cands[fi].count = 0;
          all_cands[fi].unvoiced_prob = 0.99;
          continue;
        }

      /* Penalize subharmonic multiples (2*tau, 3*tau, 4*tau, 5*tau) whenever a
       * strong higher-frequency fundamental dip already exists (standard YIN
       * fundamental-priority rule — eliminates octave-down tracking errors). */
      static constexpr double kSubharmonicSt[] = { 12.0, 19.01955, 24.0, 27.86314, 31.01955 };
      std::vector<double> rank_score (local_mins.size (), 0.0);
      for (size_t i = 0; i < local_mins.size (); ++i)
        {
          rank_score[i] = local_mins[i].cmndf;
          for (size_t j = 0; j < i; ++j)
            {
              if (local_mins[j].cmndf < 0.18 && local_mins[j].cmndf <= local_mins[i].cmndf + 0.12)
                {
                  double diff_st = local_mins[j].midi - local_mins[i].midi;
                  bool   is_sub = false;
                  for (double sh : kSubharmonicSt)
                    {
                      if (std::fabs (diff_st - sh) < 0.85)
                        {
                          is_sub = true;
                          break;
                        }
                    }
                  if (is_sub)
                    {
                      local_mins[i].prob *= 0.02;
                      rank_score[i] += 0.50;
                      break;
                    }
                }
            }
        }

      /* Sort by fundamental-prioritized rank and keep top kMaxCand */
      std::vector<size_t> order (local_mins.size ());
      std::iota (order.begin (), order.end (), 0);
      std::sort (
        order.begin (), order.end (),
        [&] (size_t a, size_t b) { return rank_score[a] < rank_score[b]; });

      size_t keep = std::min (order.size (), kMaxCand);
      double prob_sum = 0.0;
      for (size_t c = 0; c < keep; ++c)
        {
          all_cands[fi].cands[c] = local_mins[order[c]];
          prob_sum += all_cands[fi].cands[c].prob;
        }
      all_cands[fi].count = keep;

      if (keep == 0 || best_cmndf > 0.45)
        {
          all_cands[fi].unvoiced_prob = 0.92;
        }
      else
        {
          /* Unvoiced probability scales with best_cmndf */
          all_cands[fi].unvoiced_prob = std::clamp (best_cmndf * 1.15, 0.01, 0.85);
          double voiced_mass = 1.0 - all_cands[fi].unvoiced_prob;
          if (prob_sum > 1e-9)
            {
              for (size_t c = 0; c < keep; ++c)
                all_cands[fi].cands[c].prob =
                  (all_cands[fi].cands[c].prob / prob_sum) * voiced_mass;
            }
        }
    }

  {
    std::lock_guard<std::mutex> lock (g_fftw_plan_mtx);
    fftwf_destroy_plan (plan_a);
    fftwf_destroy_plan (plan_b);
    fftwf_destroy_plan (plan_inv);
    fftwf_free (fft_a);
    fftwf_free (fft_b);
    fftwf_free (fft_corr);
    fftwf_free (spec_a);
    fftwf_free (spec_b);
    fftwf_free (spec_c);
  }

  /* Viterbi HMM decoding across frames for octave-error-free pitch contour */
  constexpr size_t kNumStates = kMaxCand + 1; /* index kMaxCand = unvoiced */
  constexpr double kNegInf = -1e30;

  std::vector<std::array<double, kNumStates>> dp (n_frames_out);
  std::vector<std::array<int, kNumStates>>    back (n_frames_out);

  for (size_t s = 0; s < kNumStates; ++s)
    {
      dp[0][s] = kNegInf;
      back[0][s] = static_cast<int> (kMaxCand);
    }
  for (size_t c = 0; c < all_cands[0].count; ++c)
    dp[0][c] = std::log (std::max (1e-6, all_cands[0].cands[c].prob));
  dp[0][kMaxCand] = std::log (std::max (1e-6, all_cands[0].unvoiced_prob));

  for (size_t fi = 1; fi < n_frames_out; ++fi)
    {
      const auto & prev = all_cands[fi - 1];
      const auto & curr = all_cands[fi];

      for (size_t s = 0; s < kNumStates; ++s)
        {
          dp[fi][s] = kNegInf;
          back[fi][s] = static_cast<int> (kMaxCand);
        }

      /* Transitions into voiced candidate c */
      for (size_t c = 0; c < curr.count; ++c)
        {
          double emit = std::log (std::max (1e-6, curr.cands[c].prob));
          /* Mild preference against low subharmonic octaves */
          if (curr.cands[c].midi < 40.0)
            emit -= 0.4;

          double best_score = kNegInf;
          int    best_prev = static_cast<int> (kMaxCand);

          /* From previous voiced states */
          for (size_t p = 0; p < prev.count; ++p)
            {
              if (dp[fi - 1][p] <= kNegInf * 0.5)
                continue;
              double dm = std::fabs (curr.cands[c].midi - prev.cands[p].midi);
              double trans = 0.0;
              if (dm < 0.75)
                trans = -0.25 * dm * dm;
              else if (dm < 2.5)
                trans = -0.8 - 1.2 * dm;
              else if (std::fabs (dm - 12.0) < 1.0)
                trans = -9.5; /* strong octave-jump suppression */
              else
                trans = -3.0 - 0.55 * dm;

              double sc = dp[fi - 1][p] + trans + emit;
              if (sc > best_score)
                {
                  best_score = sc;
                  best_prev = static_cast<int> (p);
                }
            }

          /* From previous unvoiced state */
          if (dp[fi - 1][kMaxCand] > kNegInf * 0.5)
            {
              double sc = dp[fi - 1][kMaxCand] - 2.2 + emit;
              if (sc > best_score)
                {
                  best_score = sc;
                  best_prev = static_cast<int> (kMaxCand);
                }
            }

          dp[fi][c] = best_score;
          back[fi][c] = best_prev;
        }

      /* Transitions into unvoiced state */
      {
        double emit = std::log (std::max (1e-6, curr.unvoiced_prob));
        double best_score = kNegInf;
        int    best_prev = static_cast<int> (kMaxCand);

        for (size_t p = 0; p < prev.count; ++p)
          {
            if (dp[fi - 1][p] <= kNegInf * 0.5)
              continue;
            double sc = dp[fi - 1][p] - 2.4 + emit;
            if (sc > best_score)
              {
                best_score = sc;
                best_prev = static_cast<int> (p);
              }
          }
        if (dp[fi - 1][kMaxCand] > kNegInf * 0.5)
          {
            double sc = dp[fi - 1][kMaxCand] - 0.15 + emit;
            if (sc > best_score)
              {
                best_score = sc;
                best_prev = static_cast<int> (kMaxCand);
              }
          }

        dp[fi][kMaxCand] = best_score;
        back[fi][kMaxCand] = best_prev;
      }
    }

  /* Backtrack optimal path */
  int best_last = static_cast<int> (kMaxCand);
  double best_last_sc = kNegInf;
  for (size_t s = 0; s < kNumStates; ++s)
    {
      if (dp[n_frames_out - 1][s] > best_last_sc)
        {
          best_last_sc = dp[n_frames_out - 1][s];
          best_last = static_cast<int> (s);
        }
    }

  std::vector<int> path (n_frames_out, static_cast<int> (kMaxCand));
  path[n_frames_out - 1] = best_last;
  for (size_t fi = n_frames_out - 1; fi > 0; --fi)
    {
      path[fi - 1] = back[fi][static_cast<size_t> (path[fi])];
    }

  for (size_t fi = 0; fi < n_frames_out; ++fi)
    {
      int s = path[fi];
      if (s >= 0 && static_cast<size_t> (s) < all_cands[fi].count)
        {
          const auto & cand = all_cands[fi].cands[static_cast<size_t> (s)];
          out_frames[fi].orig_midi = static_cast<float> (cand.midi);
          out_frames[fi].corrected_midi = static_cast<float> (cand.midi);
          out_frames[fi].confidence =
            static_cast<float> (std::clamp (1.0 - cand.cmndf, 0.0, 1.0));
          out_frames[fi].voiced = true;
        }
    }

  /* 3-point median filter on voiced interior pitch frames to kill isolated spikes */
  if (n_frames_out >= 3)
    {
      std::vector<float> filtered (n_frames_out, 0.0f);
      for (size_t fi = 0; fi < n_frames_out; ++fi)
        filtered[fi] = out_frames[fi].orig_midi;

      for (size_t fi = 1; fi + 1 < n_frames_out; ++fi)
        {
          if (
            out_frames[fi - 1].voiced && out_frames[fi].voiced
            && out_frames[fi + 1].voiced)
            {
              float a = out_frames[fi - 1].orig_midi;
              float b = out_frames[fi].orig_midi;
              float c = out_frames[fi + 1].orig_midi;
              /* Only smooth isolated single-frame spikes > 0.8 st */
              if (std::fabs (b - a) > 0.8f && std::fabs (b - c) > 0.8f)
                {
                  float arr[3] = { a, b, c };
                  std::sort (arr, arr + 3);
                  filtered[fi] = arr[1];
                }
            }
        }
      for (size_t fi = 0; fi < n_frames_out; ++fi)
        {
          out_frames[fi].orig_midi = filtered[fi];
          out_frames[fi].corrected_midi = filtered[fi];
        }
    }
}

void
segment_notes_from_frames (
  const std::vector<VocalTuneAnalysisFrame> & frames,
  size_t                                      num_frames,
  uint32_t                                    sample_rate,
  int                                         sensitivity,
  const VocalTuneNoteParams &                 default_params,
  uint16_t                                    active_scale_mask,
  VocalTuneSnap                               snap,
  std::vector<VocalTuneNote> &                out_notes,
  uint32_t &                                  next_note_id)
{
  out_notes.clear ();
  if (frames.empty () || num_frames == 0 || sample_rate == 0)
    return;

  int sens = std::clamp (sensitivity, 0, 100);
  /* Sensitivity 0 -> coarse (large threshold, long min note); 100 -> fine */
  const double pitch_split_st = 1.45 - 0.0115 * static_cast<double> (sens);
  const double min_note_ms = 145.0 - 1.10 * static_cast<double> (sens);
  const double max_gap_ms = 42.0 - 0.22 * static_cast<double> (sens);

  const double hop_ms = 1000.0 * static_cast<double> (kHopSize)
                        / static_cast<double> (sample_rate);
  const size_t min_note_hops =
    std::max<size_t> (3, static_cast<size_t> (std::round (min_note_ms / hop_ms)));
  const size_t max_gap_hops =
    std::max<size_t> (2, static_cast<size_t> (std::round (max_gap_ms / hop_ms)));

  struct RawSeg
  {
    size_t start_fi;
    size_t end_fi; /* exclusive */
    double median_midi;
  };
  std::vector<RawSeg> segs;

  auto compute_median = [&] (size_t a, size_t b) -> double {
    std::vector<double> vals;
    vals.reserve (b - a);
    for (size_t i = a; i < b; ++i)
      {
        if (frames[i].voiced && !frames[i].sibilant && frames[i].orig_midi > 0.0f)
          vals.push_back (frames[i].orig_midi);
      }
    if (vals.empty ())
      {
        for (size_t i = a; i < b; ++i)
          if (frames[i].voiced && frames[i].orig_midi > 0.0f)
            vals.push_back (frames[i].orig_midi);
      }
    if (vals.empty ())
      return 0.0;
    /* Trim 10% onset/offset transient frames when note is long enough */
    if (vals.size () >= 10)
      {
        size_t trim = vals.size () / 10;
        vals.erase (vals.begin (), vals.begin () + static_cast<ptrdiff_t> (trim));
        vals.erase (vals.end () - static_cast<ptrdiff_t> (trim), vals.end ());
      }
    std::sort (vals.begin (), vals.end ());
    return vals[vals.size () / 2];
  };

  size_t fi = 0;
  const size_t N = frames.size ();
  while (fi < N)
    {
      if (!frames[fi].voiced || frames[fi].sibilant || frames[fi].orig_midi <= 0.0f)
        {
          ++fi;
          continue;
        }

      size_t seg_start = fi;
      double running_ref = frames[fi].orig_midi;
      size_t count_voiced = 1;
      size_t unvoiced_run = 0;
      size_t jump_run = 0;
      size_t last_voiced = fi;
      ++fi;

      while (fi < N)
        {
          if (!frames[fi].voiced || frames[fi].sibilant || frames[fi].orig_midi <= 0.0f)
            {
              unvoiced_run++;
              if (unvoiced_run > max_gap_hops)
                break;
              ++fi;
              continue;
            }

          unvoiced_run = 0;
          double cur_m = frames[fi].orig_midi;
          if (std::fabs (cur_m - running_ref) > pitch_split_st)
            {
              jump_run++;
              if (jump_run >= 2)
                {
                  /* Roll back to first frame of the pitch jump */
                  fi = fi - jump_run + 1;
                  break;
                }
            }
          else
            {
              jump_run = 0;
              /* Slow exponential update of running reference */
              double alpha = std::max (0.05, 1.0 / static_cast<double> (count_voiced + 1));
              running_ref = (1.0 - alpha) * running_ref + alpha * cur_m;
              count_voiced++;
              last_voiced = fi;
            }
          ++fi;
        }

      size_t seg_end = last_voiced + 1;
      if (seg_end > seg_start)
        {
          double med = compute_median (seg_start, seg_end);
          if (med > 0.0)
            segs.push_back ({ seg_start, seg_end, med });
        }
    }

  /* Merge very short segments into pitch-compatible adjacent neighbors or drop tiny blips */
  std::vector<RawSeg> merged;
  for (const auto & s : segs)
    {
      size_t len = s.end_fi - s.start_fi;
      if (
        !merged.empty () && (s.start_fi <= merged.back ().end_fi + max_gap_hops)
        && (std::fabs (s.median_midi - merged.back ().median_midi) < pitch_split_st * 0.72
            || len < min_note_hops / 2))
        {
          if (
            std::fabs (s.median_midi - merged.back ().median_midi)
            < std::max (0.85, pitch_split_st))
            {
              merged.back ().end_fi = s.end_fi;
              merged.back ().median_midi =
                compute_median (merged.back ().start_fi, merged.back ().end_fi);
              continue;
            }
        }
      if (len >= min_note_hops)
        {
          merged.push_back (s);
        }
    }

  /* Convert to VocalTuneNote structs */
  out_notes.reserve (merged.size ());
  for (const auto & s : merged)
    {
      int64_t start_f = static_cast<int64_t> (s.start_fi * kHopSize);
      int64_t end_f = std::min<int64_t> (
        static_cast<int64_t> (num_frames),
        static_cast<int64_t> (s.end_fi * kHopSize));
      if (end_f <= start_f)
        continue;

      VocalTuneNote n{};
      n.id = next_note_id++;
      n.start_frame = start_f;
      n.end_frame = end_f;
      n.avg_orig_midi = s.median_midi;
      n.target_midi = quantize_midi_to_mask (s.median_midi, active_scale_mask, snap);
      n.manually_moved = false;
      n.erased = false;
      n.selected = false;
      n.params = default_params;
      out_notes.push_back (n);
    }
}

void
estimate_key_and_scale (
  const std::vector<VocalTuneAnalysisFrame> & frames,
  int &                                       out_key_pc,
  VocalTuneScale &                            out_scale)
{
  out_key_pc = 0;
  out_scale = VT_SCALE_CHROMATIC;

  std::array<double, 12> hist{};
  double                 total_w = 0.0;
  for (const auto & f : frames)
    {
      if (!f.voiced || f.sibilant || f.orig_midi <= 0.0f)
        continue;
      int    pc = ((static_cast<int> (std::round (f.orig_midi)) % 12) + 12) % 12;
      double w = std::max (0.1, static_cast<double> (f.confidence));
      hist[static_cast<size_t> (pc)] += w;
      total_w += w;
    }

  if (total_w < 12.0)
    return; /* Too few voiced frames -> Chromatic fallback per Manual p.10 */

  /* Krumhansl-Kessler Major & Minor key profiles */
  static constexpr std::array<double, 12> kMajorProfile = {
    6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88
  };
  static constexpr std::array<double, 12> kMinorProfile = {
    6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17
  };

  auto pearson = [] (const std::array<double, 12> & x, const std::array<double, 12> & p, int shift) {
    double mx = 0.0, mp = 0.0;
    for (int i = 0; i < 12; ++i)
      {
        mx += x[static_cast<size_t> (i)];
        mp += p[static_cast<size_t> (i)];
      }
    mx /= 12.0;
    mp /= 12.0;
    double num = 0.0, dx2 = 0.0, dp2 = 0.0;
    for (int i = 0; i < 12; ++i)
      {
        double a = x[static_cast<size_t> ((i + shift) % 12)] - mx;
        double b = p[static_cast<size_t> (i)] - mp;
        num += a * b;
        dx2 += a * a;
        dp2 += b * b;
      }
    double den = std::sqrt (dx2 * dp2);
    return (den > 1e-12) ? (num / den) : 0.0;
  };

  double         best_r = -2.0;
  int            best_k = 0;
  VocalTuneScale best_s = VT_SCALE_CHROMATIC;

  for (int k = 0; k < 12; ++k)
    {
      double rmaj = pearson (hist, kMajorProfile, k);
      if (rmaj > best_r)
        {
          best_r = rmaj;
          best_k = k;
          best_s = VT_SCALE_MAJOR;
        }
      double rmin = pearson (hist, kMinorProfile, k);
      if (rmin > best_r)
        {
          best_r = rmin;
          best_k = k;
          best_s = VT_SCALE_MINOR;
        }
    }

  if (best_r >= 0.35)
    {
      out_key_pc = best_k;
      out_scale = best_s;
    }
}

} /* namespace katnista::vt */
