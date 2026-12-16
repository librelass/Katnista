// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "vt_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <rubberband/rubberband-c.h>
#include <vector>

namespace katnista::vt
{

KatnistaVocalTuneRenderBuffer *
render_buffer_alloc (
  uint32_t channels,
  size_t   num_frames,
  uint32_t sample_rate,
  uint64_t gen)
{
  auto * buf = new KatnistaVocalTuneRenderBuffer ();
  buf->channels = (channels == 1) ? 1u : 2u;
  buf->num_frames = num_frames;
  buf->sample_rate = sample_rate;
  buf->generation = gen;
  buf->refcount = 1;
  buf->ch[0] = (num_frames > 0) ? new float[num_frames]{} : nullptr;
  buf->ch[1] =
    (buf->channels == 2 && num_frames > 0) ? new float[num_frames]{} : nullptr;
  return buf;
}

void
render_buffer_destroy (KatnistaVocalTuneRenderBuffer * buf)
{
  if (!buf)
    return;
  delete[] buf->ch[0];
  delete[] buf->ch[1];
  delete buf;
}

namespace
{

inline double
midi_to_hz (double midi)
{
  return 440.0 * std::pow (2.0, (midi - 69.0) / 12.0);
}

void
sanitize_buffer (float * buf, size_t n)
{
  if (!buf)
    return;
  for (size_t i = 0; i < n; ++i)
    {
      float s = buf[i];
      if (!std::isfinite (s))
        s = 0.0f;
      else if (s > 4.0f)
        s = 4.0f;
      else if (s < -4.0f)
        s = -4.0f;
      buf[i] = s;
    }
}

/* Stretch a single segment [src_start, src_end) to exact length dst_len via RubberBand v3 Finer */
void
stretch_segment_r3 (
  const std::vector<float> src_ch[2],
  uint32_t                 channels,
  uint32_t                 sample_rate,
  int64_t                  src_start,
  int64_t                  src_end,
  float *                  dst_ch[2],
  int64_t                  dst_start,
  int64_t                  dst_end)
{
  const int64_t src_len = src_end - src_start;
  const int64_t dst_len = dst_end - dst_start;
  if (src_len <= 0 || dst_len <= 0)
    return;

  if (src_len == dst_len)
    {
      for (uint32_t c = 0; c < channels; ++c)
        {
          std::memcpy (
            dst_ch[c] + dst_start, src_ch[c].data () + src_start,
            static_cast<size_t> (dst_len) * sizeof (float));
        }
      return;
    }

  const double time_ratio =
    std::clamp (static_cast<double> (dst_len) / static_cast<double> (src_len),
                kMinStretchRatio, kMaxStretchRatio);

  RubberBandOptions opts =
    RubberBandOptionProcessOffline | RubberBandOptionEngineFiner
    | RubberBandOptionPitchHighQuality | RubberBandOptionFormantPreserved
    | RubberBandOptionThreadingNever
    | ((channels == 2) ? RubberBandOptionChannelsTogether : RubberBandOptionChannelsApart);

  RubberBandState rb = rubberband_new (sample_rate, channels, opts, time_ratio, 1.0);
  if (!rb)
    {
      /* Fallback linear resample if allocator fails */
      for (int64_t i = 0; i < dst_len; ++i)
        {
          double  sp = src_start + (static_cast<double> (i) / time_ratio);
          int64_t s0 = std::clamp<int64_t> (static_cast<int64_t> (sp), src_start, src_end - 1);
          int64_t s1 = std::min<int64_t> (s0 + 1, src_end - 1);
          float   f = static_cast<float> (sp - static_cast<double> (s0));
          for (uint32_t c = 0; c < channels; ++c)
            dst_ch[c][dst_start + i] =
              src_ch[c][static_cast<size_t> (s0)] * (1.0f - f)
              + src_ch[c][static_cast<size_t> (s1)] * f;
        }
      return;
    }

  rubberband_set_expected_input_duration (rb, static_cast<unsigned int> (src_len));
  const unsigned int blk = 1024;
  rubberband_set_max_process_size (rb, blk);

  /* Pass 1: study */
  for (int64_t pos = 0; pos < src_len; pos += blk)
    {
      unsigned int n =
        static_cast<unsigned int> (std::min<int64_t> (blk, src_len - pos));
      const float * in_ptrs[2] = {
        src_ch[0].data () + src_start + pos,
        (channels == 2) ? (src_ch[1].data () + src_start + pos) : nullptr
      };
      rubberband_study (rb, in_ptrs, n, (pos + n >= src_len) ? 1 : 0);
    }

  /* Pass 2: process + retrieve */
  std::vector<float> out_tmp[2];
  out_tmp[0].reserve (static_cast<size_t> (dst_len) + 2048);
  if (channels == 2)
    out_tmp[1].reserve (static_cast<size_t> (dst_len) + 2048);

  std::vector<float> chunk0 (2048);
  std::vector<float> chunk1 (2048);

  auto drain = [&] () {
    int avail = rubberband_available (rb);
    while (avail > 0)
      {
        unsigned int to_read = std::min<unsigned int> (
          static_cast<unsigned int> (avail), 2048u);
        float * out_ptrs[2] = {
          chunk0.data (), (channels == 2) ? chunk1.data () : nullptr
        };
        unsigned int got = rubberband_retrieve (rb, out_ptrs, to_read);
        if (got == 0)
          break;
        out_tmp[0].insert (out_tmp[0].end (), chunk0.begin (), chunk0.begin () + got);
        if (channels == 2)
          out_tmp[1].insert (out_tmp[1].end (), chunk1.begin (), chunk1.begin () + got);
        avail = rubberband_available (rb);
      }
  };

  for (int64_t pos = 0; pos < src_len; pos += blk)
    {
      unsigned int n =
        static_cast<unsigned int> (std::min<int64_t> (blk, src_len - pos));
      const float * in_ptrs[2] = {
        src_ch[0].data () + src_start + pos,
        (channels == 2) ? (src_ch[1].data () + src_start + pos) : nullptr
      };
      rubberband_process (rb, in_ptrs, n, (pos + n >= src_len) ? 1 : 0);
      drain ();
    }
  drain ();
  rubberband_delete (rb);

  const size_t got_len = out_tmp[0].size ();
  for (uint32_t c = 0; c < channels; ++c)
    {
      float * dst = dst_ch[c] + dst_start;
      for (int64_t i = 0; i < dst_len; ++i)
        {
          if (static_cast<size_t> (i) < got_len)
            dst[i] = out_tmp[c][static_cast<size_t> (i)];
          else
            dst[i] = 0.0f;
        }
    }
}

/* Pitch-shift time-aligned audio via RubberBand v3 R3 Finer */
void
render_pitch_r3_finer (
  const std::vector<float> aligned_ch[2],
  uint32_t                 channels,
  size_t                   num_frames,
  uint32_t                 sample_rate,
  const std::vector<double> & hop_pitch_ratio,
  const std::vector<float> &  hop_formant_corr,
  const std::vector<float> &  hop_formant_shift,
  float *                     out_ch[2])
{
  RubberBandOptions opts =
    RubberBandOptionProcessRealTime | RubberBandOptionEngineFiner
    | RubberBandOptionPitchHighQuality | RubberBandOptionFormantPreserved
    | RubberBandOptionThreadingNever
    | ((channels == 2) ? RubberBandOptionChannelsTogether : RubberBandOptionChannelsApart);

  RubberBandState rb = rubberband_new (sample_rate, channels, opts, 1.0, 1.0);
  if (!rb)
    {
      for (uint32_t c = 0; c < channels; ++c)
        std::memcpy (out_ch[c], aligned_ch[c].data (), num_frames * sizeof (float));
      return;
    }

  rubberband_set_max_process_size (rb, kHopSize);
  const unsigned int start_pad = rubberband_get_preferred_start_pad (rb);
  const unsigned int start_delay = rubberband_get_start_delay (rb);

  std::vector<float> gathered[2];
  gathered[0].reserve (num_frames + start_delay + 4096);
  if (channels == 2)
    gathered[1].reserve (num_frames + start_delay + 4096);

  std::vector<float> zero_hop (kHopSize, 0.0f);
  std::vector<float> tmp0 (2048);
  std::vector<float> tmp1 (2048);

  auto drain = [&] () {
    int avail = rubberband_available (rb);
    while (avail > 0)
      {
        unsigned int n = std::min<unsigned int> (static_cast<unsigned int> (avail), 2048u);
        float *      ptrs[2] = { tmp0.data (), (channels == 2) ? tmp1.data () : nullptr };
        unsigned int got = rubberband_retrieve (rb, ptrs, n);
        if (got == 0)
          break;
        gathered[0].insert (gathered[0].end (), tmp0.begin (), tmp0.begin () + got);
        if (channels == 2)
          gathered[1].insert (gathered[1].end (), tmp1.begin (), tmp1.begin () + got);
        avail = rubberband_available (rb);
      }
  };

  /* Pre-settle initial pitch/formant ratio before feeding start_pad */
  if (!hop_pitch_ratio.empty ())
    rubberband_set_pitch_scale (rb, std::clamp (hop_pitch_ratio[0], 0.25, 4.0));

  /* Feed preferred start pad */
  unsigned int pad_rem = start_pad;
  while (pad_rem > 0)
    {
      unsigned int  n = std::min<unsigned int> (pad_rem, kHopSize);
      const float * ptrs[2] = { zero_hop.data (), (channels == 2) ? zero_hop.data () : nullptr };
      rubberband_process (rb, ptrs, n, 0);
      drain ();
      pad_rem -= n;
    }

  /* Feed audio in kHopSize blocks with frame-accurate pitch & formant updates.
   * RubberBand R3 Finer's internal input-stage analysis window centers ~4 hops
   * (512 samples) ahead of the current process cursor; applying a 4-hop lookahead
   * keeps dynamic vibrato cancellation and note transitions tightly phase-aligned. */
  const size_t kLookaheadHops = 4;
  const size_t n_hops = (num_frames + kHopSize - 1) / kHopSize;
  for (size_t h = 0; h < n_hops; ++h)
    {
      const size_t start = h * kHopSize;
      const size_t n = std::min<size_t> (kHopSize, num_frames - start);
      const size_t lh =
        hop_pitch_ratio.empty () ? 0 : std::min (hop_pitch_ratio.size () - 1, h + kLookaheadHops);

      double ratio = (lh < hop_pitch_ratio.size ()) ? hop_pitch_ratio[lh] : 1.0;
      ratio = std::clamp (ratio, 0.25, 4.0);
      rubberband_set_pitch_scale (rb, ratio);

      float fc = (lh < hop_formant_corr.size ()) ? hop_formant_corr[lh] : 100.0f;
      float fs_st = (lh < hop_formant_shift.size ()) ? hop_formant_shift[lh] : 0.0f;
      /* Formant correction 100% -> formant scale = 1.0 * 2^(shift/12) (preserved)
       * Formant correction 0% -> formant scale follows pitch ratio (chipmunk/shifted) */
      double w_preserve = std::clamp (static_cast<double> (fc) / 100.0, 0.0, 1.0);
      double base_fscale = std::pow (ratio, 1.0 - w_preserve);
      double shift_mul = std::pow (2.0, std::clamp (static_cast<double> (fs_st), -12.0, 12.0) / 12.0);
      double formant_scale = std::clamp (base_fscale * shift_mul, 0.25, 4.0);
      rubberband_set_formant_scale (rb, formant_scale);

      const float * ptrs[2] = {
        aligned_ch[0].data () + start,
        (channels == 2) ? (aligned_ch[1].data () + start) : nullptr
      };
      rubberband_process (rb, ptrs, static_cast<unsigned int> (n), 0);
      drain ();
    }

  /* Flush trailing latency */
  unsigned int tail = start_delay + 4096u;
  while (tail > 0)
    {
      unsigned int  n = std::min<unsigned int> (tail, kHopSize);
      const float * ptrs[2] = { zero_hop.data (), (channels == 2) ? zero_hop.data () : nullptr };
      rubberband_process (rb, ptrs, n, (tail <= kHopSize) ? 1 : 0);
      drain ();
      tail -= n;
    }
  rubberband_delete (rb);

  for (uint32_t c = 0; c < channels; ++c)
    {
      for (size_t i = 0; i < num_frames; ++i)
        {
          size_t idx = i + start_delay;
          out_ch[c][i] = (idx < gathered[c].size ()) ? gathered[c][idx] : 0.0f;
        }
    }
}

/* Clean-room Time-Domain PSOLA pitch synthesizer for fast low-CPU preview */
void
render_pitch_psola (
  const std::vector<float> aligned_ch[2],
  uint32_t                 channels,
  size_t                   num_frames,
  uint32_t                 sample_rate,
  const std::vector<double> & hop_orig_midi,
  const std::vector<double> & hop_corr_midi,
  const std::vector<bool> &   hop_voiced,
  float *                     out_ch[2])
{
  const float * mono = aligned_ch[0].data ();
  const size_t  n_hops = hop_orig_midi.size ();

  /* Step 1: Locate pitch-synchronous analysis epochs (local positive peaks) */
  struct Epoch
  {
    int64_t pos;
    double  period;
  };
  std::vector<Epoch> epochs;
  epochs.reserve (num_frames / 128 + 16);

  int64_t cur = 0;
  while (cur < static_cast<int64_t> (num_frames))
    {
      size_t h = std::min (n_hops - 1, static_cast<size_t> (cur) / kHopSize);
      if (!hop_voiced[h] || hop_orig_midi[h] <= 0.0)
        {
          cur += static_cast<int64_t> (kHopSize);
          continue;
        }
      double f0 = midi_to_hz (hop_orig_midi[h]);
      double T0 = std::clamp (static_cast<double> (sample_rate) / f0, 24.0, 1024.0);

      /* Refine peak within +/- 0.35*T0 around cur */
      int64_t search_rad = static_cast<int64_t> (std::max (4.0, T0 * 0.35));
      int64_t lo = std::max<int64_t> (0, cur - search_rad);
      int64_t hi = std::min<int64_t> (static_cast<int64_t> (num_frames) - 1, cur + search_rad);
      if (!epochs.empty ())
        lo = std::max<int64_t> (lo, epochs.back ().pos + static_cast<int64_t> (T0 * 0.55));
      if (lo > hi)
        {
          cur += static_cast<int64_t> (std::round (T0));
          continue;
        }

      int64_t best_p = lo;
      float   best_v = mono[static_cast<size_t> (lo)];
      for (int64_t p = lo + 1; p <= hi; ++p)
        {
          if (mono[static_cast<size_t> (p)] > best_v)
            {
              best_v = mono[static_cast<size_t> (p)];
              best_p = p;
            }
        }
      epochs.push_back ({ best_p, T0 });
      cur = best_p + static_cast<int64_t> (std::round (T0));
    }

  if (epochs.empty ())
    {
      for (uint32_t c = 0; c < channels; ++c)
        std::memcpy (out_ch[c], aligned_ch[c].data (), num_frames * sizeof (float));
      return;
    }

  /* Step 2: Overlap-add Hann grains spaced at target synthesis periods */
  std::vector<float> acc[2];
  acc[0].assign (num_frames, 0.0f);
  if (channels == 2)
    acc[1].assign (num_frames, 0.0f);
  std::vector<float> wsum (num_frames, 0.0f);

  size_t epoch_cursor = 0;
  double synth_pos = static_cast<double> (epochs[0].pos);
  constexpr double kPi = 3.14159265358979323846;

  while (synth_pos < static_cast<double> (num_frames))
    {
      int64_t sp = static_cast<int64_t> (std::llround (synth_pos));
      size_t  h = std::min (n_hops - 1, static_cast<size_t> (std::max<int64_t> (0, sp)) / kHopSize);

      if (!hop_voiced[h] || hop_orig_midi[h] <= 0.0 || hop_corr_midi[h] <= 0.0)
        {
          synth_pos += static_cast<double> (kHopSize);
          continue;
        }

      /* Advance epoch_cursor to nearest epoch */
      while (
        epoch_cursor + 1 < epochs.size ()
        && std::llabs (epochs[epoch_cursor + 1].pos - sp)
             <= std::llabs (epochs[epoch_cursor].pos - sp))
        {
          epoch_cursor++;
        }

      const Epoch & ep = epochs[epoch_cursor];
      if (std::llabs (ep.pos - sp) > static_cast<int64_t> (ep.period * 2.5))
        {
          synth_pos += static_cast<double> (kHopSize);
          continue;
        }

      const double f_target = midi_to_hz (hop_corr_midi[h]);
      const double T_synth =
        std::clamp (static_cast<double> (sample_rate) / f_target, 24.0, 1024.0);

      const int64_t half_win =
        static_cast<int64_t> (std::clamp (std::round (ep.period), 24.0, 1024.0));
      const double inv_half = 1.0 / static_cast<double> (half_win);

      for (int64_t k = -half_win; k <= half_win; ++k)
        {
          int64_t dst_i = sp + k;
          int64_t src_i = ep.pos + k;
          if (
            dst_i < 0 || dst_i >= static_cast<int64_t> (num_frames) || src_i < 0
            || src_i >= static_cast<int64_t> (num_frames))
            continue;

          float w = static_cast<float> (0.5 * (1.0 + std::cos (kPi * static_cast<double> (k) * inv_half)));
          wsum[static_cast<size_t> (dst_i)] += w;
          for (uint32_t c = 0; c < channels; ++c)
            acc[c][static_cast<size_t> (dst_i)] += w * aligned_ch[c][static_cast<size_t> (src_i)];
        }

      synth_pos += T_synth;
    }

  for (size_t i = 0; i < num_frames; ++i)
    {
      float w = wsum[i];
      if (w > 1e-4f)
        {
          float inv = 1.0f / w;
          for (uint32_t c = 0; c < channels; ++c)
            out_ch[c][i] = acc[c][i] * inv;
        }
      else
        {
          for (uint32_t c = 0; c < channels; ++c)
            out_ch[c][i] = aligned_ch[c][i];
        }
    }
}

} /* anonymous namespace */

KatnistaVocalTuneRenderBuffer *
synthesize_vocal_tune (
  const std::vector<float>                    src_ch[2],
  uint32_t                                    channels,
  uint32_t                                    sample_rate,
  VocalTuneMode                               mode,
  VocalTuneEngine                             engine,
  bool                                        sibilance_protect,
  float                                       global_volume_db,
  const std::vector<VocalTuneAnalysisFrame> & frames,
  const std::vector<VocalTuneNote> &          notes,
  const std::vector<VocalTuneAnchor> &        anchors,
  uint64_t                                    generation)
{
  const size_t num_frames = src_ch[0].size ();
  channels = (channels == 1) ? 1u : 2u;
  auto * out = render_buffer_alloc (channels, num_frames, sample_rate, generation);
  if (num_frames == 0 || sample_rate == 0)
    return out;

  /* Step 1: Piecewise Anchor / Stretch-Point Time Mapping */
  std::vector<TimeSegment> segs =
    build_time_segments (anchors, static_cast<int64_t> (num_frames));

  std::vector<float> aligned[2];
  aligned[0].assign (num_frames, 0.0f);
  if (channels == 2)
    aligned[1].assign (num_frames, 0.0f);
  float * aligned_ptrs[2] = {
    aligned[0].data (), (channels == 2) ? aligned[1].data () : nullptr
  };

  bool any_stretched = false;
  for (const auto & s : segs)
    {
      if (s.src_end - s.src_start != s.dst_end - s.dst_start)
        any_stretched = true;
    }

  if (!any_stretched)
    {
      for (uint32_t c = 0; c < channels; ++c)
        std::memcpy (aligned[c].data (), src_ch[c].data (), num_frames * sizeof (float));
    }
  else
    {
      for (const auto & s : segs)
        {
          stretch_segment_r3 (
            src_ch, channels, sample_rate, s.src_start, s.src_end,
            aligned_ptrs, s.dst_start, s.dst_end);
        }

      /* Smooth 6ms boundary blend ONLY across edges touching a stretched segment,
       * leaving unstretched regions strictly bit-accurate outside bounding anchors. */
      const int64_t xfade = std::max<int64_t> (
        16, static_cast<int64_t> (sample_rate * 0.004));
      for (size_t si = 0; si + 1 < segs.size (); ++si)
        {
          bool left_st = (segs[si].src_end - segs[si].src_start)
                         != (segs[si].dst_end - segs[si].dst_start);
          bool right_st = (segs[si + 1].src_end - segs[si + 1].src_start)
                          != (segs[si + 1].dst_end - segs[si + 1].dst_start);
          if (!left_st && !right_st)
            continue;
          /* Tiny de-click smoothing purely inside the stretched side of the boundary */
          int64_t b = segs[si].dst_end;
          if (left_st && !right_st)
            {
              int64_t len = std::min<int64_t> (xfade, b - segs[si].dst_start);
              if (len > 4 && b < static_cast<int64_t> (num_frames))
                {
                  for (uint32_t c = 0; c < channels; ++c)
                    {
                      float target_val = aligned[c][static_cast<size_t> (b)];
                      float edge_diff = target_val - aligned[c][static_cast<size_t> (b - 1)];
                      for (int64_t k = 0; k < len; ++k)
                        {
                          float w = static_cast<float> (k + 1) / static_cast<float> (len);
                          aligned[c][static_cast<size_t> (b - len + k)] += edge_diff * w * 0.5f;
                        }
                    }
                }
            }
          else if (!left_st && right_st)
            {
              int64_t len = std::min<int64_t> (xfade, segs[si + 1].dst_end - b);
              if (len > 4 && b > 0)
                {
                  for (uint32_t c = 0; c < channels; ++c)
                    {
                      float prev_val = aligned[c][static_cast<size_t> (b - 1)];
                      float edge_diff = prev_val - aligned[c][static_cast<size_t> (b)];
                      for (int64_t k = 0; k < len; ++k)
                        {
                          float w = 1.0f - static_cast<float> (k) / static_cast<float> (len);
                          aligned[c][static_cast<size_t> (b + k)] += edge_diff * w * 0.5f;
                        }
                    }
                }
            }
        }
    }

  /* Mode 2: Time Only — zero pitch alteration! Bit-accurate outside bounding anchors. */
  if (mode == VOCAL_TUNE_MODE_TIME_ONLY)
    {
      const float g_lin =
        (std::fabs (global_volume_db) < 1e-4f)
          ? 1.0f
          : std::pow (10.0f, std::clamp (global_volume_db, -40.0f, 12.0f) / 20.0f);

      for (uint32_t c = 0; c < channels; ++c)
        {
          if (g_lin == 1.0f)
            {
              std::memcpy (out->ch[c], aligned[c].data (), num_frames * sizeof (float));
            }
          else
            {
              for (size_t i = 0; i < num_frames; ++i)
                out->ch[c][i] = aligned[c][i] * g_lin;
            }
          sanitize_buffer (out->ch[c], num_frames);
        }
      return out;
    }

  /* Mode 1: Pitch and Time */
  std::vector<VocalTuneAnalysisFrame> local_frames = frames;
  std::vector<float>                  src_gain_hop;
  std::vector<float>                  src_fc_hop;
  std::vector<float>                  src_fs_hop;
  compute_pitch_curve (
    local_frames, notes, sample_rate, &src_gain_hop, &src_fc_hop, &src_fs_hop);

  const size_t n_target_hops = (num_frames + kHopSize - 1) / kHopSize;
  std::vector<double> hop_orig_midi (n_target_hops, 0.0);
  std::vector<double> hop_corr_midi (n_target_hops, 0.0);
  std::vector<double> hop_pitch_ratio (n_target_hops, 1.0);
  std::vector<float>  hop_gain (n_target_hops, 1.0f);
  std::vector<float>  hop_fc (n_target_hops, 100.0f);
  std::vector<float>  hop_fs (n_target_hops, 0.0f);
  std::vector<bool>   hop_voiced (n_target_hops, false);
  std::vector<bool>   hop_bypass (n_target_hops, true);

  bool any_pitch_or_formant_change = false;
  for (size_t th = 0; th < n_target_hops; ++th)
    {
      int64_t tgt_frame = static_cast<int64_t> (th * kHopSize + kHopSize / 2);
      int64_t src_frame = map_target_to_source (
        anchors, static_cast<int64_t> (num_frames), tgt_frame);
      size_t sh = local_frames.empty ()
                    ? 0
                    : std::min (
                        local_frames.size () - 1,
                        static_cast<size_t> (std::max<int64_t> (0, src_frame)) / kHopSize);

      if (!local_frames.empty ())
        {
          const auto & f = local_frames[sh];
          hop_gain[th] = (sh < src_gain_hop.size ()) ? src_gain_hop[sh] : 1.0f;
          hop_fc[th] = (sh < src_fc_hop.size ()) ? src_fc_hop[sh] : 100.0f;
          hop_fs[th] = (sh < src_fs_hop.size ()) ? src_fs_hop[sh] : 0.0f;

          const bool sib_bypass = sibilance_protect && f.sibilant;
          if (f.voiced && !sib_bypass && f.orig_midi > 0.0f && f.corrected_midi > 0.0f)
            {
              double diff_st =
                static_cast<double> (f.corrected_midi) - static_cast<double> (f.orig_midi);
              double ratio = std::pow (2.0, diff_st / 12.0);
              hop_orig_midi[th] = f.orig_midi;
              hop_corr_midi[th] = f.corrected_midi;
              hop_pitch_ratio[th] = std::clamp (ratio, 0.25, 4.0);
              hop_voiced[th] = true;
              if (std::fabs (diff_st) > 1e-3 || std::fabs (hop_fs[th]) > 1e-3)
                {
                  hop_bypass[th] = false;
                  any_pitch_or_formant_change = true;
                }
            }
        }
    }

  /* Propagate nearest voiced pitch/formant ratio into surrounding unvoiced/silent
   * hops so RubberBand's 2048-sample analysis window is already pre-settled at the
   * exact target pitch ratio before each note onset (unvoiced frames are crossfaded
   * to dry aligned audio via hop_bypass anyway). */
  if (any_pitch_or_formant_change && n_target_hops > 0)
    {
      /* Backward fill so leading silence before a note pre-settles to that note's onset ratio */
      size_t next_voiced = n_target_hops;
      for (size_t i = n_target_hops; i-- > 0;)
        {
          if (hop_voiced[i])
            {
              next_voiced = i;
            }
          else if (next_voiced < n_target_hops)
            {
              hop_pitch_ratio[i] = hop_pitch_ratio[next_voiced];
              hop_fc[i] = hop_fc[next_voiced];
              hop_fs[i] = hop_fs[next_voiced];
            }
        }
      /* Forward fill trailing unvoiced hops after the last voiced hop */
      size_t last_voiced = n_target_hops;
      for (size_t i = n_target_hops; i-- > 0;)
        {
          if (hop_voiced[i])
            {
              last_voiced = i;
              break;
            }
        }
      if (last_voiced < n_target_hops)
        {
          for (size_t i = last_voiced + 1; i < n_target_hops; ++i)
            {
              hop_pitch_ratio[i] = hop_pitch_ratio[last_voiced];
              hop_fc[i] = hop_fc[last_voiced];
              hop_fs[i] = hop_fs[last_voiced];
            }
        }
    }

  /* Run selected pitch synthesis engine (or fast-path bypass if zero pitch change) */
  if (!any_pitch_or_formant_change)
    {
      for (uint32_t c = 0; c < channels; ++c)
        std::memcpy (out->ch[c], aligned[c].data (), num_frames * sizeof (float));
    }
  else
    {
      if (engine == VOCAL_TUNE_ENGINE_PSOLA)
        {
          render_pitch_psola (
            aligned, channels, num_frames, sample_rate,
            hop_orig_midi, hop_corr_midi, hop_voiced, out->ch);
        }
      else
        {
          render_pitch_r3_finer (
            aligned, channels, num_frames, sample_rate,
            hop_pitch_ratio, hop_fc, hop_fs, out->ch);
        }

      /* Smooth crossfade (5ms) between pitched output and original time-aligned
       * audio for sibilance protection, unvoiced frames, and erased notes */
      const float alpha = 1.0f / std::max (1.0f, static_cast<float> (sample_rate) * 0.005f);
      float       wet_w = hop_bypass[0] ? 0.0f : 1.0f;
      for (size_t i = 0; i < num_frames; ++i)
        {
          size_t th = std::min (n_target_hops - 1, i / kHopSize);
          float  target_w = hop_bypass[th] ? 0.0f : 1.0f;
          wet_w += (target_w - wet_w) * alpha;
          for (uint32_t c = 0; c < channels; ++c)
            {
              out->ch[c][i] =
                aligned[c][i] * (1.0f - wet_w) + out->ch[c][i] * wet_w;
            }
        }
    }

  /* Smooth per-note gain envelope (12ms cosine-like smoothing) + global volume */
  const float g_global =
    std::pow (10.0f, std::clamp (global_volume_db, -40.0f, 12.0f) / 20.0f);
  const float g_alpha = 1.0f / std::max (1.0f, static_cast<float> (sample_rate) * 0.012f);
  float       cur_gain = hop_gain[0] * g_global;
  for (size_t i = 0; i < num_frames; ++i)
    {
      size_t th = std::min (n_target_hops - 1, i / kHopSize);
      float  tgt_gain = hop_gain[th] * g_global;
      cur_gain += (tgt_gain - cur_gain) * g_alpha;
      for (uint32_t c = 0; c < channels; ++c)
        {
          out->ch[c][i] *= cur_gain;
        }
    }

  for (uint32_t c = 0; c < channels; ++c)
    sanitize_buffer (out->ch[c], num_frames);

  return out;
}

} /* namespace katnista::vt */
