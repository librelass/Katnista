// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "vt_internal.hpp"

#include <algorithm>
#include <cmath>

namespace katnista::vt
{

std::vector<TimeSegment>
build_time_segments (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames)
{
  std::vector<TimeSegment> segs;
  if (total_frames <= 0)
    return segs;

  int64_t prev_src = 0;
  int64_t prev_dst = 0;

  for (const auto & a : anchors)
    {
      if (a.source_frame <= prev_src || a.source_frame >= total_frames)
        continue;
      if (a.target_frame <= prev_dst || a.target_frame >= total_frames)
        continue;

      TimeSegment seg{};
      seg.src_start = prev_src;
      seg.src_end = a.source_frame;
      seg.dst_start = prev_dst;
      seg.dst_end = a.target_frame;
      seg.ratio = static_cast<double> (seg.dst_end - seg.dst_start)
                  / static_cast<double> (seg.src_end - seg.src_start);
      segs.push_back (seg);

      prev_src = a.source_frame;
      prev_dst = a.target_frame;
    }

  if (prev_src < total_frames && prev_dst < total_frames)
    {
      TimeSegment tail{};
      tail.src_start = prev_src;
      tail.src_end = total_frames;
      tail.dst_start = prev_dst;
      tail.dst_end = total_frames;
      tail.ratio = static_cast<double> (tail.dst_end - tail.dst_start)
                   / static_cast<double> (tail.src_end - tail.src_start);
      segs.push_back (tail);
    }

  return segs;
}

int64_t
map_source_to_target (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  int64_t                              source_frame)
{
  if (total_frames <= 0)
    return 0;
  if (source_frame <= 0)
    return 0;
  if (source_frame >= total_frames)
    return total_frames;
  if (anchors.empty ())
    return source_frame;

  int64_t prev_src = 0;
  int64_t prev_dst = 0;
  for (const auto & a : anchors)
    {
      if (source_frame <= a.source_frame)
        {
          double frac = static_cast<double> (source_frame - prev_src)
                        / static_cast<double> (std::max<int64_t> (1, a.source_frame - prev_src));
          return prev_dst
                 + static_cast<int64_t> (
                   std::llround (frac * static_cast<double> (a.target_frame - prev_dst)));
        }
      prev_src = a.source_frame;
      prev_dst = a.target_frame;
    }

  double frac = static_cast<double> (source_frame - prev_src)
                / static_cast<double> (std::max<int64_t> (1, total_frames - prev_src));
  return prev_dst
         + static_cast<int64_t> (
           std::llround (frac * static_cast<double> (total_frames - prev_dst)));
}

int64_t
map_target_to_source (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  int64_t                              target_frame)
{
  if (total_frames <= 0)
    return 0;
  if (target_frame <= 0)
    return 0;
  if (target_frame >= total_frames)
    return total_frames;
  if (anchors.empty ())
    return target_frame;

  int64_t prev_src = 0;
  int64_t prev_dst = 0;
  for (const auto & a : anchors)
    {
      if (target_frame <= a.target_frame)
        {
          double frac = static_cast<double> (target_frame - prev_dst)
                        / static_cast<double> (std::max<int64_t> (1, a.target_frame - prev_dst));
          return prev_src
                 + static_cast<int64_t> (
                   std::llround (frac * static_cast<double> (a.source_frame - prev_src)));
        }
      prev_src = a.source_frame;
      prev_dst = a.target_frame;
    }

  double frac = static_cast<double> (target_frame - prev_dst)
                / static_cast<double> (std::max<int64_t> (1, total_frames - prev_dst));
  return prev_src
         + static_cast<int64_t> (
           std::llround (frac * static_cast<double> (total_frames - prev_src)));
}

bool
clamp_anchor_target (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  size_t                               idx,
  int64_t                              requested_target,
  int64_t &                            out_clamped_target)
{
  if (idx >= anchors.size () || total_frames <= 2)
    return false;

  const int64_t left_src = (idx == 0) ? 0 : anchors[idx - 1].source_frame;
  const int64_t left_dst = (idx == 0) ? 0 : anchors[idx - 1].target_frame;
  const int64_t right_src =
    (idx + 1 < anchors.size ()) ? anchors[idx + 1].source_frame : total_frames;
  const int64_t right_dst =
    (idx + 1 < anchors.size ()) ? anchors[idx + 1].target_frame : total_frames;

  const int64_t src_left_len = anchors[idx].source_frame - left_src;
  const int64_t src_right_len = right_src - anchors[idx].source_frame;
  if (src_left_len <= 0 || src_right_len <= 0)
    return false;

  /* Left segment ratio: (dst - left_dst) / src_left_len in [0.33, 3.00] */
  const int64_t min_from_left =
    left_dst + static_cast<int64_t> (std::ceil (src_left_len * kMinStretchRatio));
  const int64_t max_from_left =
    left_dst + static_cast<int64_t> (std::floor (src_left_len * kMaxStretchRatio));

  /* Right segment ratio: (right_dst - dst) / src_right_len in [0.33, 3.00] */
  const int64_t min_from_right =
    right_dst - static_cast<int64_t> (std::floor (src_right_len * kMaxStretchRatio));
  const int64_t max_from_right =
    right_dst - static_cast<int64_t> (std::ceil (src_right_len * kMinStretchRatio));

  int64_t lo = std::max ({ left_dst + 1, min_from_left, min_from_right });
  int64_t hi = std::min ({ right_dst - 1, max_from_left, max_from_right });
  if (lo > hi)
    {
      out_clamped_target = anchors[idx].target_frame;
      return true;
    }

  out_clamped_target = std::clamp (requested_target, lo, hi);
  return true;
}

double
segment_stretch_ratio (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  int                                  anchor_index)
{
  if (total_frames <= 0)
    return 1.0;

  int64_t s0 = 0, d0 = 0, s1 = total_frames, d1 = total_frames;
  if (anchor_index < 0)
    {
      if (!anchors.empty ())
        {
          s1 = anchors[0].source_frame;
          d1 = anchors[0].target_frame;
        }
    }
  else
    {
      size_t idx = static_cast<size_t> (anchor_index);
      if (idx >= anchors.size ())
        return 1.0;
      s0 = anchors[idx].source_frame;
      d0 = anchors[idx].target_frame;
      if (idx + 1 < anchors.size ())
        {
          s1 = anchors[idx + 1].source_frame;
          d1 = anchors[idx + 1].target_frame;
        }
    }

  if (s1 <= s0)
    return 1.0;
  return static_cast<double> (d1 - d0) / static_cast<double> (s1 - s0);
}

} /* namespace katnista::vt */
