// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#ifndef __DSP_VOCAL_TUNE_INTERNAL_HPP__
#define __DSP_VOCAL_TUNE_INTERNAL_HPP__

#include "dsp/vocal_tune.h"

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace katnista::vt
{

inline constexpr uint32_t kHopSize = 128;
inline constexpr uint32_t kYinWindow = 2048;
inline constexpr double   kMinStretchRatio = 0.33;
inline constexpr double   kMaxStretchRatio = 3.00;
inline constexpr double   kMinFreqHz = 50.0;
inline constexpr double   kMaxFreqHz = 1400.0;

struct EditSnapshot
{
  VocalTuneMode                mode;
  VocalTuneEngine              engine;
  bool                         sibilance_protect;
  int                          note_sensitivity;
  int                          key_pc;
  VocalTuneScale               scale;
  VocalTuneSnap                snap;
  float                        global_volume_db;
  std::vector<VocalTuneNote>   notes;
  std::vector<VocalTuneAnchor> anchors;
};

struct TimeSegment
{
  int64_t src_start;
  int64_t src_end;
  int64_t dst_start;
  int64_t dst_end;
  double  ratio; /* (dst_end - dst_start) / (src_end - src_start) */
};

/* Scale pitch-class mask helpers */
uint16_t
scale_mask (int key_pc, VocalTuneScale scale);

bool
is_pc_in_mask (uint16_t mask, int pc);

double
quantize_midi_to_mask (double midi, uint16_t mask, VocalTuneSnap snap);

/* Analyzer (analyzer.cpp) */
void
run_pitch_and_sibilance_analysis (
  const float *                       mono,
  size_t                              num_frames,
  uint32_t                            sample_rate,
  std::vector<VocalTuneAnalysisFrame> & out_frames);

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
  uint32_t &                                  next_note_id);

void
estimate_key_and_scale (
  const std::vector<VocalTuneAnalysisFrame> & frames,
  int &                                       out_key_pc,
  VocalTuneScale &                            out_scale);

/* Pitch curve generator (pitch_curve.cpp) */
void
compute_pitch_curve (
  std::vector<VocalTuneAnalysisFrame> & frames,
  const std::vector<VocalTuneNote> &    notes,
  uint32_t                              sample_rate,
  std::vector<float> *                  out_gain_per_frame = nullptr,
  std::vector<float> *                  out_formant_corr_per_frame = nullptr,
  std::vector<float> *                  out_formant_shift_per_frame = nullptr);

/* Time map (time_map.cpp) */
std::vector<TimeSegment>
build_time_segments (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames);

int64_t
map_source_to_target (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  int64_t                              source_frame);

int64_t
map_target_to_source (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  int64_t                              target_frame);

bool
clamp_anchor_target (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  size_t                               idx,
  int64_t                              requested_target,
  int64_t &                            out_clamped_target);

double
segment_stretch_ratio (
  const std::vector<VocalTuneAnchor> & anchors,
  int64_t                              total_frames,
  int                                  anchor_index);

/* Synthesizer (synthesizer.cpp) */
KatnistaVocalTuneRenderBuffer *
render_buffer_alloc (uint32_t channels, size_t num_frames, uint32_t sample_rate, uint64_t gen);

void
render_buffer_destroy (KatnistaVocalTuneRenderBuffer * buf);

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
  uint64_t                                    generation);

} /* namespace katnista::vt */

struct KatnistaVocalTuneState
{
  std::atomic<int32_t> refcount{ 1 };

  /* Source audio (immutable copy so AUDIO_POOL is never mutated) */
  std::vector<float> src_ch[2];
  uint32_t           channels = 0;
  size_t             num_frames = 0;
  uint32_t           sample_rate = 48000;

  /* Configuration */
  std::atomic<bool>    active{ true };
  VocalTuneMode        mode = VOCAL_TUNE_MODE_PITCH_AND_TIME;
  VocalTuneEngine      engine = VOCAL_TUNE_ENGINE_R3_FINER;
  bool                 sibilance_protect = true;
  int                  note_sensitivity = 60;
  int                  key_pc = 0;
  VocalTuneScale       scale = VT_SCALE_CHROMATIC;
  int                  chord_track_key_pc = 0;
  VocalTuneScale       chord_track_scale = VT_SCALE_CHROMATIC;
  VocalTuneSnap        snap = VT_SNAP_SCALE;
  VocalTuneAutoAnchors auto_anchors = VT_AUTO_ANCHORS_SINGLE_NOTE;
  float                global_volume_db = 0.0f;
  VocalTuneNoteParams  default_params = vocal_tune_params_default ();

  /* Analysis & edit state */
  std::vector<VocalTuneAnalysisFrame> frames;
  std::vector<VocalTuneNote>          notes;
  std::vector<VocalTuneNote>          initial_notes;
  std::vector<VocalTuneAnchor>        anchors;
  uint32_t                            next_note_id = 1;

  /* Unlimited Undo / Redo */
  std::vector<katnista::vt::EditSnapshot> undo_stack;
  std::vector<katnista::vt::EditSnapshot> redo_stack;

  /* Lock-free RT published buffer + safe non-RT deferred reclamation */
  std::atomic<KatnistaVocalTuneRenderBuffer *>  published_buf{ nullptr };
  std::atomic<uint32_t>                         rt_acquiring{ 0 };
  std::atomic<uint64_t>                         render_gen{ 0 };
  std::vector<KatnistaVocalTuneRenderBuffer *>  retired_bufs;

  /* Background render worker */
  std::mutex              state_mtx;
  std::mutex              worker_mtx;
  std::condition_variable worker_cv;
  std::condition_variable done_cv;
  uint64_t                requested_gen = 0;
  uint64_t                completed_gen = 0;
  bool                    worker_stop = false;
  std::thread             worker_thread;
};

#endif /* __DSP_VOCAL_TUNE_INTERNAL_HPP__ */
