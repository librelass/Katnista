// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "vt_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace katnista::vt;

namespace
{

uint16_t
active_scale_mask_unlocked (const KatnistaVocalTuneState * self)
{
  if (self->scale == VT_SCALE_SYNC_CHORD_TRACK)
    return scale_mask (self->chord_track_key_pc, self->chord_track_scale);
  return scale_mask (self->key_pc, self->scale);
}

EditSnapshot
capture_snapshot_unlocked (const KatnistaVocalTuneState * self)
{
  EditSnapshot s{};
  s.mode = self->mode;
  s.engine = self->engine;
  s.sibilance_protect = self->sibilance_protect;
  s.note_sensitivity = self->note_sensitivity;
  s.key_pc = self->key_pc;
  s.scale = self->scale;
  s.snap = self->snap;
  s.global_volume_db = self->global_volume_db;
  s.notes = self->notes;
  s.anchors = self->anchors;
  return s;
}

void
restore_snapshot_unlocked (KatnistaVocalTuneState * self, const EditSnapshot & s)
{
  self->mode = s.mode;
  self->engine = s.engine;
  self->sibilance_protect = s.sibilance_protect;
  self->note_sensitivity = s.note_sensitivity;
  self->key_pc = s.key_pc;
  self->scale = s.scale;
  self->snap = s.snap;
  self->global_volume_db = s.global_volume_db;
  self->notes = s.notes;
  self->anchors = s.anchors;
}

void
sweep_retired_unlocked (KatnistaVocalTuneState * self)
{
  auto it = self->retired_bufs.begin ();
  while (it != self->retired_bufs.end ())
    {
      KatnistaVocalTuneRenderBuffer * b = *it;
      if (!b || __atomic_load_n (&b->refcount, __ATOMIC_ACQUIRE) <= 0)
        {
          if (b)
            render_buffer_destroy (b);
          it = self->retired_bufs.erase (it);
        }
      else
        {
          ++it;
        }
    }
}

void
publish_buffer (
  KatnistaVocalTuneState *        self,
  KatnistaVocalTuneRenderBuffer * new_buf)
{
  std::lock_guard<std::mutex> lk (self->worker_mtx);
  KatnistaVocalTuneRenderBuffer * old_buf =
    self->published_buf.exchange (new_buf, std::memory_order_acq_rel);

  /* Wait for any concurrent RT acquire that loaded old_buf before exchange to
   * finish incrementing refcount (strictly bounded to a few nanoseconds). */
  while (self->rt_acquiring.load (std::memory_order_acquire) != 0)
    {
      std::this_thread::yield ();
    }

  if (old_buf)
    {
      __atomic_sub_fetch (&old_buf->refcount, 1, __ATOMIC_ACQ_REL);
      self->retired_bufs.push_back (old_buf);
    }

  sweep_retired_unlocked (self);
}

void
worker_loop (KatnistaVocalTuneState * self)
{
  while (true)
    {
      uint64_t gen_to_render = 0;
      {
        std::unique_lock<std::mutex> lk (self->worker_mtx);
        self->worker_cv.wait (lk, [&] () {
          return self->worker_stop || self->requested_gen > self->completed_gen;
        });
        if (self->worker_stop)
          break;
        gen_to_render = self->requested_gen;
      }

      /* Snapshot inputs under state_mtx, render completely lock-free */
      std::vector<float>                  src_copy[2];
      uint32_t                            ch = 0;
      uint32_t                            sr = 48000;
      VocalTuneMode                       mode = VOCAL_TUNE_MODE_PITCH_AND_TIME;
      VocalTuneEngine                     eng = VOCAL_TUNE_ENGINE_R3_FINER;
      bool                                sib = true;
      float                               gvol = 0.0f;
      std::vector<VocalTuneAnalysisFrame> frames;
      std::vector<VocalTuneNote>          notes;
      std::vector<VocalTuneAnchor>        anchors;
      {
        std::lock_guard<std::mutex> lk (self->state_mtx);
        ch = self->channels;
        sr = self->sample_rate;
        mode = self->mode;
        eng = self->engine;
        sib = self->sibilance_protect;
        gvol = self->global_volume_db;
        src_copy[0] = self->src_ch[0];
        if (ch == 2)
          src_copy[1] = self->src_ch[1];
        frames = self->frames;
        notes = self->notes;
        anchors = self->anchors;
      }

      KatnistaVocalTuneRenderBuffer * rendered = synthesize_vocal_tune (
        src_copy, ch, sr, mode, eng, sib, gvol, frames, notes, anchors,
        gen_to_render);

      if (rendered)
        publish_buffer (self, rendered);

      {
        std::lock_guard<std::mutex> lk (self->worker_mtx);
        if (gen_to_render > self->completed_gen)
          self->completed_gen = gen_to_render;
      }
      self->done_cv.notify_all ();
    }
}

void
insert_anchor_sorted_unlocked (
  std::vector<VocalTuneAnchor> & anchors,
  int64_t                        total_frames,
  int64_t                        src_frame,
  int64_t                        dst_frame)
{
  if (src_frame <= 16 || src_frame >= total_frames - 16)
    return;
  if (dst_frame <= 16 || dst_frame >= total_frames - 16)
    return;
  for (const auto & a : anchors)
    {
      if (std::llabs (a.source_frame - src_frame) < 64)
        return;
    }
  anchors.push_back ({ src_frame, dst_frame });
  std::sort (
    anchors.begin (), anchors.end (),
    [] (const VocalTuneAnchor & a, const VocalTuneAnchor & b) {
      return a.source_frame < b.source_frame;
    });
}

} /* anonymous namespace */

extern "C" {

VocalTuneNoteParams
vocal_tune_params_default (void)
{
  VocalTuneNoteParams p{};
  p.retune_time_ms = 70.0f;
  p.retune_amount_pct = 80.0f;
  p.pitch_quantization_pct = 100.0f;
  p.volume_db = 0.0f;
  p.formant_correction_pct = 100.0f;
  p.formant_shift_st = 0.0f;
  p.vibrato_depth_pct = 0.0f;
  p.vibrato_rate_hz = 5.0f;
  p.vibrato_pre_delay_ms = 500.0f;
  p.vibrato_rate_delay_ms = 1000.0f;
  return p;
}

VocalTuneNoteParams
vocal_tune_params_no_correction (void)
{
  VocalTuneNoteParams p = vocal_tune_params_default ();
  p.retune_amount_pct = 0.0f;
  p.pitch_quantization_pct = 0.0f;
  p.vibrato_depth_pct = 0.0f;
  return p;
}

VocalTuneNoteParams
vocal_tune_params_smooth (void)
{
  VocalTuneNoteParams p = vocal_tune_params_default ();
  p.retune_time_ms = 150.0f;
  p.retune_amount_pct = 55.0f;
  p.pitch_quantization_pct = 85.0f;
  p.formant_correction_pct = 100.0f;
  return p;
}

VocalTuneNoteParams
vocal_tune_params_robotic (void)
{
  VocalTuneNoteParams p = vocal_tune_params_default ();
  p.retune_time_ms = 0.0f;
  p.retune_amount_pct = 100.0f;
  p.pitch_quantization_pct = 100.0f;
  p.vibrato_depth_pct = 0.0f;
  return p;
}

KatnistaVocalTuneState *
vocal_tune_state_new (
  const float * const * src_channels,
  uint32_t              channels,
  size_t                num_frames,
  uint32_t              sample_rate,
  VocalTuneMode         mode)
{
  auto * self = new KatnistaVocalTuneState ();
  self->mode = mode;
  self->active.store (true);
  self->sample_rate = (sample_rate > 0) ? sample_rate : 48000u;
  self->channels = (channels == 1) ? 1u : 2u;
  self->num_frames = num_frames;

  if (src_channels && num_frames > 0)
    {
      self->src_ch[0].assign (src_channels[0], src_channels[0] + num_frames);
      if (self->channels == 2 && src_channels[1])
        self->src_ch[1].assign (src_channels[1], src_channels[1] + num_frames);
      else if (self->channels == 2)
        self->src_ch[1] = self->src_ch[0];
    }

  self->worker_thread = std::thread (worker_loop, self);
  return self;
}

KatnistaVocalTuneState *
vocal_tune_state_ref (KatnistaVocalTuneState * self)
{
  if (!self)
    return nullptr;
  self->refcount.fetch_add (1, std::memory_order_relaxed);
  return self;
}

void
vocal_tune_state_free (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  if (self->refcount.fetch_sub (1, std::memory_order_acq_rel) != 1)
    return;

  {
    std::lock_guard<std::mutex> lk (self->worker_mtx);
    self->worker_stop = true;
  }
  self->worker_cv.notify_all ();
  if (self->worker_thread.joinable ())
    self->worker_thread.join ();

  publish_buffer (self, nullptr);
  {
    std::lock_guard<std::mutex> lk (self->worker_mtx);
    for (KatnistaVocalTuneRenderBuffer * b : self->retired_bufs)
      {
        if (b)
          render_buffer_destroy (b);
      }
    self->retired_bufs.clear ();
  }
  delete self;
}

void
vocal_tune_state_set_source (
  KatnistaVocalTuneState * self,
  const float * const *    src_channels,
  uint32_t                 channels,
  size_t                   num_frames,
  uint32_t                 sample_rate)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->sample_rate = (sample_rate > 0) ? sample_rate : 48000u;
  self->channels = (channels == 1) ? 1u : 2u;
  self->num_frames = num_frames;
  self->src_ch[0].clear ();
  self->src_ch[1].clear ();
  if (src_channels && num_frames > 0)
    {
      self->src_ch[0].assign (src_channels[0], src_channels[0] + num_frames);
      if (self->channels == 2 && src_channels[1])
        self->src_ch[1].assign (src_channels[1], src_channels[1] + num_frames);
      else if (self->channels == 2)
        self->src_ch[1] = self->src_ch[0];
    }
}

void
vocal_tune_analyze (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (self->src_ch[0].empty ())
    return;

  /* Analyze left channel (or mono) cleanly per Manual p.9 */
  run_pitch_and_sibilance_analysis (
    self->src_ch[0].data (), self->num_frames, self->sample_rate, self->frames);

  uint16_t mask = active_scale_mask_unlocked (self);
  segment_notes_from_frames (
    self->frames, self->num_frames, self->sample_rate, self->note_sensitivity,
    self->default_params, mask, self->snap, self->notes, self->next_note_id);
  self->initial_notes = self->notes;
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

void
vocal_tune_resegment (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (self->frames.empty ())
    return;
  uint16_t mask = active_scale_mask_unlocked (self);
  segment_notes_from_frames (
    self->frames, self->num_frames, self->sample_rate, self->note_sensitivity,
    self->default_params, mask, self->snap, self->notes, self->next_note_id);
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

void
vocal_tune_detect_key_scale (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (self->frames.empty ())
    return;
  estimate_key_and_scale (self->frames, self->key_pc, self->scale);
  uint16_t mask = active_scale_mask_unlocked (self);
  for (auto & n : self->notes)
    {
      if (!n.manually_moved)
        n.target_midi = quantize_midi_to_mask (n.avg_orig_midi, mask, self->snap);
    }
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

void
vocal_tune_recompute_pitch_curve (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

bool
vocal_tune_render_sync (KatnistaVocalTuneState * self)
{
  if (!self)
    return false;
  uint64_t gen = self->render_gen.fetch_add (1, std::memory_order_acq_rel) + 1;

  std::vector<float>                  src_copy[2];
  uint32_t                            ch = 0;
  uint32_t                            sr = 48000;
  VocalTuneMode                       mode = VOCAL_TUNE_MODE_PITCH_AND_TIME;
  VocalTuneEngine                     eng = VOCAL_TUNE_ENGINE_R3_FINER;
  bool                                sib = true;
  float                               gvol = 0.0f;
  std::vector<VocalTuneAnalysisFrame> frames;
  std::vector<VocalTuneNote>          notes;
  std::vector<VocalTuneAnchor>        anchors;
  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    ch = self->channels;
    sr = self->sample_rate;
    mode = self->mode;
    eng = self->engine;
    sib = self->sibilance_protect;
    gvol = self->global_volume_db;
    src_copy[0] = self->src_ch[0];
    if (ch == 2)
      src_copy[1] = self->src_ch[1];
    frames = self->frames;
    notes = self->notes;
    anchors = self->anchors;
  }

  KatnistaVocalTuneRenderBuffer * buf = synthesize_vocal_tune (
    src_copy, ch, sr, mode, eng, sib, gvol, frames, notes, anchors, gen);
  if (!buf)
    return false;

  publish_buffer (self, buf);
  return true;
}

void
vocal_tune_request_render_async (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  uint64_t gen = self->render_gen.fetch_add (1, std::memory_order_acq_rel) + 1;
  {
    std::lock_guard<std::mutex> lk (self->worker_mtx);
    self->requested_gen = gen;
  }
  self->worker_cv.notify_one ();
}

void
vocal_tune_wait_render (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::unique_lock<std::mutex> lk (self->worker_mtx);
  self->done_cv.wait (lk, [&] () {
    return self->worker_stop || self->completed_gen >= self->requested_gen;
  });
}

KatnistaVocalTuneRenderBuffer *
vocal_tune_acquire_render_buffer_rt (KatnistaVocalTuneState * self)
{
  if (!self || !self->active.load (std::memory_order_acquire))
    return nullptr;

  /* Wait-free RT acquire paired with non-RT publish_buffer() drain:
   * incrementing rt_acquiring before loading published_buf guarantees old_buf
   * cannot have its publisher ref dropped or be freed before refcount++. */
  self->rt_acquiring.fetch_add (1, std::memory_order_acq_rel);
  KatnistaVocalTuneRenderBuffer * buf =
    self->published_buf.load (std::memory_order_acquire);
  if (buf)
    {
      __atomic_add_fetch (&buf->refcount, 1, __ATOMIC_ACQ_REL);
    }
  self->rt_acquiring.fetch_sub (1, std::memory_order_release);
  return buf;
}

void
vocal_tune_release_render_buffer_rt (KatnistaVocalTuneRenderBuffer * buf)
{
  if (!buf)
    return;
  /* Strictly RT-safe: only decrement refcount; deallocation happens exclusively
   * on non-RT threads inside publish_buffer() / vocal_tune_state_free(). */
  __atomic_sub_fetch (&buf->refcount, 1, __ATOMIC_ACQ_REL);
}

/* --- Getters & setters --- */

bool
vocal_tune_get_active (const KatnistaVocalTuneState * self)
{
  return self ? self->active.load (std::memory_order_acquire) : false;
}

void
vocal_tune_set_active (KatnistaVocalTuneState * self, bool active)
{
  if (self)
    self->active.store (active, std::memory_order_release);
}

VocalTuneMode
vocal_tune_get_mode (const KatnistaVocalTuneState * self)
{
  return self ? self->mode : VOCAL_TUNE_MODE_PITCH_AND_TIME;
}

void
vocal_tune_set_mode (KatnistaVocalTuneState * self, VocalTuneMode mode)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->mode = mode;
}

VocalTuneEngine
vocal_tune_get_engine (const KatnistaVocalTuneState * self)
{
  return self ? self->engine : VOCAL_TUNE_ENGINE_R3_FINER;
}

void
vocal_tune_set_engine (KatnistaVocalTuneState * self, VocalTuneEngine engine)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->engine = engine;
}

bool
vocal_tune_get_sibilance_protect (const KatnistaVocalTuneState * self)
{
  return self ? self->sibilance_protect : true;
}

void
vocal_tune_set_sibilance_protect (KatnistaVocalTuneState * self, bool enable)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->sibilance_protect = enable;
}

int
vocal_tune_get_note_sensitivity (const KatnistaVocalTuneState * self)
{
  return self ? self->note_sensitivity : 60;
}

void
vocal_tune_set_note_sensitivity (KatnistaVocalTuneState * self, int sensitivity)
{
  if (!self)
    return;
  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    int clamped = std::clamp (sensitivity, 0, 100);
    if (clamped == self->note_sensitivity)
      return;
    self->undo_stack.push_back (capture_snapshot_unlocked (self));
    self->redo_stack.clear ();
    self->note_sensitivity = clamped;
  }
  vocal_tune_resegment (self);
}

int
vocal_tune_get_key (const KatnistaVocalTuneState * self)
{
  return self ? self->key_pc : 0;
}

void
vocal_tune_set_key (KatnistaVocalTuneState * self, int key_pc)
{
  if (!self)
    return;
  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    self->undo_stack.push_back (capture_snapshot_unlocked (self));
    self->redo_stack.clear ();
    self->key_pc = ((key_pc % 12) + 12) % 12;
  }
  vocal_tune_requantize_notes (self);
}

VocalTuneScale
vocal_tune_get_scale (const KatnistaVocalTuneState * self)
{
  return self ? self->scale : VT_SCALE_CHROMATIC;
}

void
vocal_tune_set_scale (KatnistaVocalTuneState * self, VocalTuneScale scale)
{
  if (!self)
    return;
  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    self->undo_stack.push_back (capture_snapshot_unlocked (self));
    self->redo_stack.clear ();
    self->scale = scale;
  }
  vocal_tune_requantize_notes (self);
}

void
vocal_tune_set_chord_track_scale (
  KatnistaVocalTuneState * self,
  int                      key_pc,
  VocalTuneScale           effective_scale)
{
  if (!self)
    return;
  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    self->chord_track_key_pc = ((key_pc % 12) + 12) % 12;
    self->chord_track_scale = effective_scale;
  }
  if (self->scale == VT_SCALE_SYNC_CHORD_TRACK)
    vocal_tune_requantize_notes (self);
}

VocalTuneSnap
vocal_tune_get_snap (const KatnistaVocalTuneState * self)
{
  return self ? self->snap : VT_SNAP_SCALE;
}

void
vocal_tune_set_snap (KatnistaVocalTuneState * self, VocalTuneSnap snap)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->snap = snap;
}

VocalTuneAutoAnchors
vocal_tune_get_auto_anchors (const KatnistaVocalTuneState * self)
{
  return self ? self->auto_anchors : VT_AUTO_ANCHORS_SINGLE_NOTE;
}

void
vocal_tune_set_auto_anchors (
  KatnistaVocalTuneState * self,
  VocalTuneAutoAnchors     mode)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->auto_anchors = mode;
}

float
vocal_tune_get_global_volume_db (const KatnistaVocalTuneState * self)
{
  return self ? self->global_volume_db : 0.0f;
}

void
vocal_tune_set_global_volume_db (KatnistaVocalTuneState * self, float db)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->global_volume_db = std::clamp (db, -40.0f, 12.0f);
}

size_t
vocal_tune_get_source_frames (const KatnistaVocalTuneState * self)
{
  return self ? self->num_frames : 0;
}

uint32_t
vocal_tune_get_channels (const KatnistaVocalTuneState * self)
{
  return self ? self->channels : 0;
}

uint32_t
vocal_tune_get_sample_rate (const KatnistaVocalTuneState * self)
{
  return self ? self->sample_rate : 48000u;
}

uint32_t
vocal_tune_get_hop_size (const KatnistaVocalTuneState * self)
{
  (void) self;
  return kHopSize;
}

const float *
vocal_tune_get_source_channel (const KatnistaVocalTuneState * self, uint32_t ch)
{
  if (!self || ch >= 2 || self->src_ch[ch].empty ())
    return nullptr;
  return self->src_ch[ch].data ();
}

size_t
vocal_tune_get_analysis_frame_count (const KatnistaVocalTuneState * self)
{
  return self ? self->frames.size () : 0;
}

const VocalTuneAnalysisFrame *
vocal_tune_get_analysis_frames (const KatnistaVocalTuneState * self)
{
  return (self && !self->frames.empty ()) ? self->frames.data () : nullptr;
}

size_t
vocal_tune_get_note_count (const KatnistaVocalTuneState * self)
{
  return self ? self->notes.size () : 0;
}

const VocalTuneNote *
vocal_tune_get_notes (const KatnistaVocalTuneState * self)
{
  return (self && !self->notes.empty ()) ? self->notes.data () : nullptr;
}

/* --- Undo / Redo --- */

void
vocal_tune_push_undo_snapshot (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->undo_stack.push_back (capture_snapshot_unlocked (self));
  self->redo_stack.clear ();
}

bool
vocal_tune_can_undo (const KatnistaVocalTuneState * self)
{
  return self && !self->undo_stack.empty ();
}

bool
vocal_tune_can_redo (const KatnistaVocalTuneState * self)
{
  return self && !self->redo_stack.empty ();
}

bool
vocal_tune_undo (KatnistaVocalTuneState * self)
{
  if (!self)
    return false;
  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    if (self->undo_stack.empty ())
      return false;
    self->redo_stack.push_back (capture_snapshot_unlocked (self));
    restore_snapshot_unlocked (self, self->undo_stack.back ());
    self->undo_stack.pop_back ();
    compute_pitch_curve (self->frames, self->notes, self->sample_rate);
  }
  return true;
}

bool
vocal_tune_redo (KatnistaVocalTuneState * self)
{
  if (!self)
    return false;
  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    if (self->redo_stack.empty ())
      return false;
    self->undo_stack.push_back (capture_snapshot_unlocked (self));
    restore_snapshot_unlocked (self, self->redo_stack.back ());
    self->redo_stack.pop_back ();
    compute_pitch_curve (self->frames, self->notes, self->sample_rate);
  }
  return true;
}

void
vocal_tune_clear_undo (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->undo_stack.clear ();
  self->redo_stack.clear ();
}

/* --- Selection & Note Editing --- */

void
vocal_tune_select_all (KatnistaVocalTuneState * self, bool select)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  for (auto & n : self->notes)
    n.selected = select && !n.erased;
}

void
vocal_tune_select_note (
  KatnistaVocalTuneState * self,
  size_t                   index,
  bool                     additive)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (!additive)
    {
      for (auto & n : self->notes)
        n.selected = false;
    }
  if (index < self->notes.size () && !self->notes[index].erased)
    {
      self->notes[index].selected =
        additive ? !self->notes[index].selected : true;
    }
}

void
vocal_tune_select_notes_in_rect (
  KatnistaVocalTuneState * self,
  int64_t                  start_target_frame,
  int64_t                  end_target_frame,
  double                   min_midi,
  double                   max_midi,
  bool                     additive)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (start_target_frame > end_target_frame)
    std::swap (start_target_frame, end_target_frame);
  if (min_midi > max_midi)
    std::swap (min_midi, max_midi);

  if (!additive)
    {
      for (auto & n : self->notes)
        n.selected = false;
    }

  for (auto & n : self->notes)
    {
      if (n.erased)
        continue;
      int64_t t0 = map_source_to_target (
        self->anchors, static_cast<int64_t> (self->num_frames), n.start_frame);
      int64_t t1 = map_source_to_target (
        self->anchors, static_cast<int64_t> (self->num_frames), n.end_frame);
      bool x_hit = (t1 >= start_target_frame && t0 <= end_target_frame);
      bool y_hit = (n.target_midi + 0.5 >= min_midi && n.target_midi - 0.5 <= max_midi);
      if (x_hit && y_hit)
        n.selected = true;
    }
}

size_t
vocal_tune_get_selected_note_count (const KatnistaVocalTuneState * self)
{
  if (!self)
    return 0;
  size_t cnt = 0;
  for (const auto & n : self->notes)
    if (n.selected && !n.erased)
      cnt++;
  return cnt;
}

VocalTuneNoteParams
vocal_tune_get_active_params (
  const KatnistaVocalTuneState * self,
  bool *                         out_pq_applicable)
{
  if (out_pq_applicable)
    *out_pq_applicable = true;
  if (!self)
    return vocal_tune_params_default ();

  bool   any_sel = false;
  size_t count = 0;
  bool   any_auto = false;
  VocalTuneNoteParams sum{};

  for (const auto & n : self->notes)
    {
      if (n.selected && !n.erased)
        {
          any_sel = true;
          break;
        }
    }

  for (const auto & n : self->notes)
    {
      if (n.erased)
        continue;
      if (any_sel && !n.selected)
        continue;
      sum.retune_time_ms += n.params.retune_time_ms;
      sum.retune_amount_pct += n.params.retune_amount_pct;
      sum.pitch_quantization_pct += n.params.pitch_quantization_pct;
      sum.volume_db += n.params.volume_db;
      sum.formant_correction_pct += n.params.formant_correction_pct;
      sum.formant_shift_st += n.params.formant_shift_st;
      sum.vibrato_depth_pct += n.params.vibrato_depth_pct;
      sum.vibrato_rate_hz += n.params.vibrato_rate_hz;
      sum.vibrato_pre_delay_ms += n.params.vibrato_pre_delay_ms;
      sum.vibrato_rate_delay_ms += n.params.vibrato_rate_delay_ms;
      if (!n.manually_moved)
        any_auto = true;
      count++;
    }

  if (count == 0)
    return self->default_params;

  float inv = 1.0f / static_cast<float> (count);
  sum.retune_time_ms *= inv;
  sum.retune_amount_pct *= inv;
  sum.pitch_quantization_pct *= inv;
  sum.volume_db *= inv;
  sum.formant_correction_pct *= inv;
  sum.formant_shift_st *= inv;
  sum.vibrato_depth_pct *= inv;
  sum.vibrato_rate_hz *= inv;
  sum.vibrato_pre_delay_ms *= inv;
  sum.vibrato_rate_delay_ms *= inv;
  if (out_pq_applicable)
    *out_pq_applicable = any_auto;
  return sum;
}

void
vocal_tune_apply_params_to_selection (
  KatnistaVocalTuneState *    self,
  const VocalTuneNoteParams * params,
  bool                        record_undo)
{
  if (!self || !params)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (record_undo)
    {
      self->undo_stack.push_back (capture_snapshot_unlocked (self));
      self->redo_stack.clear ();
    }
  bool any_sel = false;
  for (const auto & n : self->notes)
    if (n.selected && !n.erased)
      {
        any_sel = true;
        break;
      }

  if (!any_sel)
    self->default_params = *params;

  for (auto & n : self->notes)
    {
      if (n.erased)
        continue;
      if (!any_sel || n.selected)
        n.params = *params;
    }
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

void
vocal_tune_set_param_field (
  KatnistaVocalTuneState * self,
  VocalTuneParamField      field,
  float                    value,
  bool                     record_undo)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (record_undo)
    {
      self->undo_stack.push_back (capture_snapshot_unlocked (self));
      self->redo_stack.clear ();
    }

  auto apply_one = [&] (VocalTuneNoteParams & p) {
    switch (field)
      {
      case VT_PARAM_RETUNE_TIME:
        p.retune_time_ms = std::clamp (value, 0.0f, 500.0f);
        break;
      case VT_PARAM_RETUNE_AMOUNT:
        p.retune_amount_pct = std::clamp (value, 0.0f, 100.0f);
        break;
      case VT_PARAM_PITCH_QUANTIZATION:
        p.pitch_quantization_pct = std::clamp (value, 0.0f, 100.0f);
        break;
      case VT_PARAM_VOLUME_DB:
        p.volume_db = std::clamp (value, -40.0f, 12.0f);
        break;
      case VT_PARAM_FORMANT_CORRECTION:
        p.formant_correction_pct = std::clamp (value, 0.0f, 100.0f);
        break;
      case VT_PARAM_FORMANT_SHIFT:
        p.formant_shift_st = std::clamp (value, -12.0f, 12.0f);
        break;
      case VT_PARAM_VIBRATO_DEPTH:
        p.vibrato_depth_pct = std::clamp (value, 0.0f, 100.0f);
        break;
      case VT_PARAM_VIBRATO_RATE:
        p.vibrato_rate_hz = std::clamp (value, 2.0f, 8.0f);
        break;
      case VT_PARAM_VIBRATO_PRE_DELAY:
        p.vibrato_pre_delay_ms = std::clamp (value, 0.0f, 2000.0f);
        break;
      case VT_PARAM_VIBRATO_RATE_DELAY:
        p.vibrato_rate_delay_ms = std::clamp (value, 0.0f, 2000.0f);
        break;
      }
  };

  bool any_sel = false;
  for (const auto & n : self->notes)
    if (n.selected && !n.erased)
      {
        any_sel = true;
        break;
      }

  if (!any_sel)
    apply_one (self->default_params);

  for (auto & n : self->notes)
    {
      if (n.erased)
        continue;
      if (!any_sel || n.selected)
        apply_one (n.params);
    }
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

void
vocal_tune_transpose_selected_notes (
  KatnistaVocalTuneState * self,
  double                   delta_semitones,
  bool                     record_undo)
{
  if (!self || std::fabs (delta_semitones) < 1e-6)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (record_undo)
    {
      self->undo_stack.push_back (capture_snapshot_unlocked (self));
      self->redo_stack.clear ();
    }

  uint16_t mask = active_scale_mask_unlocked (self);
  for (auto & n : self->notes)
    {
      if (!n.selected || n.erased)
        continue;
      double next_m = std::clamp (n.target_midi + delta_semitones, 24.0, 108.0);
      n.target_midi = quantize_midi_to_mask (next_m, mask, self->snap);
      n.manually_moved = true;
    }
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

bool
vocal_tune_split_note (
  KatnistaVocalTuneState * self,
  size_t                   note_index,
  int64_t                  split_target_frame)
{
  if (!self)
    return false;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (note_index >= self->notes.size ())
    return false;

  int64_t split_src = map_target_to_source (
    self->anchors, static_cast<int64_t> (self->num_frames), split_target_frame);
  VocalTuneNote & orig = self->notes[note_index];
  const int64_t   min_len = static_cast<int64_t> (kHopSize * 2);
  if (split_src <= orig.start_frame + min_len || split_src >= orig.end_frame - min_len)
    return false;

  self->undo_stack.push_back (capture_snapshot_unlocked (self));
  self->redo_stack.clear ();

  VocalTuneNote right = orig;
  right.id = self->next_note_id++;
  right.start_frame = split_src;
  right.selected = false;

  orig.end_frame = split_src;

  /* Recompute average original pitch for each half */
  auto recompute_avg = [&] (VocalTuneNote & n) {
    std::vector<double> vals;
    for (const auto & f : self->frames)
      {
        if (
          f.center_frame >= n.start_frame && f.center_frame < n.end_frame
          && f.voiced && f.orig_midi > 0.0f)
          vals.push_back (f.orig_midi);
      }
    if (!vals.empty ())
      {
        std::sort (vals.begin (), vals.end ());
        n.avg_orig_midi = vals[vals.size () / 2];
        if (!n.manually_moved)
          {
            n.target_midi = quantize_midi_to_mask (
              n.avg_orig_midi, active_scale_mask_unlocked (self), self->snap);
          }
      }
  };
  recompute_avg (orig);
  recompute_avg (right);

  self->notes.insert (
    self->notes.begin () + static_cast<ptrdiff_t> (note_index + 1), right);
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
  return true;
}

bool
vocal_tune_erase_note (KatnistaVocalTuneState * self, size_t note_index)
{
  if (!self)
    return false;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (note_index >= self->notes.size () || self->notes[note_index].erased)
    return false;

  self->undo_stack.push_back (capture_snapshot_unlocked (self));
  self->redo_stack.clear ();
  self->notes[note_index].erased = true;
  self->notes[note_index].selected = false;
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
  return true;
}

void
vocal_tune_reset_note_data (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  self->undo_stack.clear ();
  self->redo_stack.clear ();
  self->anchors.clear ();
  self->global_volume_db = 0.0f;
  self->default_params = vocal_tune_params_default ();
  if (!self->initial_notes.empty ())
    {
      self->notes = self->initial_notes;
    }
  else if (!self->frames.empty ())
    {
      uint16_t mask = active_scale_mask_unlocked (self);
      segment_notes_from_frames (
        self->frames, self->num_frames, self->sample_rate, self->note_sensitivity,
        self->default_params, mask, self->snap, self->notes, self->next_note_id);
      self->initial_notes = self->notes;
    }
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

void
vocal_tune_requantize_notes (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  uint16_t mask = active_scale_mask_unlocked (self);
  for (auto & n : self->notes)
    {
      if (!n.manually_moved)
        n.target_midi = quantize_midi_to_mask (n.avg_orig_midi, mask, self->snap);
    }
  compute_pitch_curve (self->frames, self->notes, self->sample_rate);
}

bool
vocal_tune_is_pitch_class_in_scale (
  const KatnistaVocalTuneState * self,
  int                            pitch_class)
{
  if (!self)
    return true;
  return is_pc_in_mask (active_scale_mask_unlocked (self), pitch_class);
}

double
vocal_tune_quantize_midi (const KatnistaVocalTuneState * self, double midi_note)
{
  if (!self)
    return std::round (midi_note);
  return quantize_midi_to_mask (
    midi_note, active_scale_mask_unlocked (self), self->snap);
}

/* --- Anchor / Stretch-Point Timing Map --- */

size_t
vocal_tune_get_anchor_count (const KatnistaVocalTuneState * self)
{
  return self ? self->anchors.size () : 0;
}

const VocalTuneAnchor *
vocal_tune_get_anchors (const KatnistaVocalTuneState * self)
{
  return (self && !self->anchors.empty ()) ? self->anchors.data () : nullptr;
}

int
vocal_tune_add_anchor_at_target (
  KatnistaVocalTuneState * self,
  int64_t                  target_frame)
{
  if (!self || self->num_frames < 64)
    return -1;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  const int64_t total = static_cast<int64_t> (self->num_frames);
  if (target_frame <= 16 || target_frame >= total - 16)
    return -1;

  int64_t src_frame = map_target_to_source (self->anchors, total, target_frame);

  self->undo_stack.push_back (capture_snapshot_unlocked (self));
  self->redo_stack.clear ();

  /* Apply Auto-Anchors policy in Pitch & Time mode (Manual p.15 & p.46) */
  if (
    self->mode == VOCAL_TUNE_MODE_PITCH_AND_TIME && !self->notes.empty ()
    && self->auto_anchors != VT_AUTO_ANCHORS_NONE)
    {
      /* Find note containing or closest to src_frame */
      size_t best_idx = self->notes.size ();
      int64_t best_dist = static_cast<int64_t> (self->sample_rate);
      for (size_t i = 0; i < self->notes.size (); ++i)
        {
          if (self->notes[i].erased)
            continue;
          int64_t d = 0;
          if (src_frame < self->notes[i].start_frame)
            d = self->notes[i].start_frame - src_frame;
          else if (src_frame > self->notes[i].end_frame)
            d = src_frame - self->notes[i].end_frame;
          if (d < best_dist)
            {
              best_dist = d;
              best_idx = i;
            }
        }

      if (best_idx < self->notes.size ())
        {
          size_t grp_l = best_idx;
          size_t grp_r = best_idx;
          if (self->auto_anchors == VT_AUTO_ANCHORS_ADJACENT_GROUP)
            {
              const int64_t max_gap =
                static_cast<int64_t> (std::llround (0.100 * self->sample_rate));
              while (
                grp_l > 0
                && (self->notes[grp_l].start_frame - self->notes[grp_l - 1].end_frame)
                     <= max_gap)
                {
                  grp_l--;
                }
              while (
                grp_r + 1 < self->notes.size ()
                && (self->notes[grp_r + 1].start_frame - self->notes[grp_r].end_frame)
                     <= max_gap)
                {
                  grp_r++;
                }
            }

          int64_t b_left = self->notes[grp_l].start_frame;
          int64_t b_right = self->notes[grp_r].end_frame;
          insert_anchor_sorted_unlocked (
            self->anchors, total, b_left,
            map_source_to_target (self->anchors, total, b_left));
          insert_anchor_sorted_unlocked (
            self->anchors, total, b_right,
            map_source_to_target (self->anchors, total, b_right));
        }
    }

  insert_anchor_sorted_unlocked (self->anchors, total, src_frame, target_frame);

  for (size_t i = 0; i < self->anchors.size (); ++i)
    {
      if (std::llabs (self->anchors[i].source_frame - src_frame) < 64)
        return static_cast<int> (i);
    }
  return -1;
}

int
vocal_tune_add_anchor_exact (
  KatnistaVocalTuneState * self,
  int64_t                  source_frame,
  int64_t                  target_frame)
{
  if (!self || self->num_frames < 64)
    return -1;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  const int64_t total = static_cast<int64_t> (self->num_frames);
  self->undo_stack.push_back (capture_snapshot_unlocked (self));
  self->redo_stack.clear ();
  insert_anchor_sorted_unlocked (self->anchors, total, source_frame, target_frame);
  for (size_t i = 0; i < self->anchors.size (); ++i)
    {
      if (std::llabs (self->anchors[i].source_frame - source_frame) < 64)
        return static_cast<int> (i);
    }
  return -1;
}

bool
vocal_tune_move_anchor (
  KatnistaVocalTuneState * self,
  size_t                   anchor_index,
  int64_t                  new_target_frame,
  bool                     record_undo)
{
  if (!self)
    return false;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  int64_t clamped = 0;
  if (!clamp_anchor_target (
        self->anchors, static_cast<int64_t> (self->num_frames), anchor_index,
        new_target_frame, clamped))
    return false;

  if (clamped == self->anchors[anchor_index].target_frame)
    return true;

  if (record_undo)
    {
      self->undo_stack.push_back (capture_snapshot_unlocked (self));
      self->redo_stack.clear ();
    }
  self->anchors[anchor_index].target_frame = clamped;
  return true;
}

bool
vocal_tune_remove_anchor (KatnistaVocalTuneState * self, size_t anchor_index)
{
  if (!self)
    return false;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (anchor_index >= self->anchors.size ())
    return false;
  self->undo_stack.push_back (capture_snapshot_unlocked (self));
  self->redo_stack.clear ();
  self->anchors.erase (
    self->anchors.begin () + static_cast<ptrdiff_t> (anchor_index));
  return true;
}

void
vocal_tune_clear_anchors (KatnistaVocalTuneState * self)
{
  if (!self)
    return;
  std::lock_guard<std::mutex> lk (self->state_mtx);
  if (self->anchors.empty ())
    return;
  self->undo_stack.push_back (capture_snapshot_unlocked (self));
  self->redo_stack.clear ();
  self->anchors.clear ();
}

double
vocal_tune_get_segment_stretch_ratio (
  const KatnistaVocalTuneState * self,
  int                            anchor_index)
{
  if (!self)
    return 1.0;
  return segment_stretch_ratio (
    self->anchors, static_cast<int64_t> (self->num_frames), anchor_index);
}

int64_t
vocal_tune_source_to_target_frame (
  const KatnistaVocalTuneState * self,
  int64_t                        source_frame)
{
  if (!self)
    return source_frame;
  return map_source_to_target (
    self->anchors, static_cast<int64_t> (self->num_frames), source_frame);
}

int64_t
vocal_tune_target_to_source_frame (
  const KatnistaVocalTuneState * self,
  int64_t                        target_frame)
{
  if (!self)
    return target_frame;
  return map_target_to_source (
    self->anchors, static_cast<int64_t> (self->num_frames), target_frame);
}

void
vocal_tune_apply_preset (
  KatnistaVocalTuneState * self,
  const VocalTunePreset *  preset)
{
  if (!self || !preset)
    return;
  vocal_tune_apply_params_to_selection (self, &preset->params, true);
}

void
vocal_tune_midi_to_name (int midi_note, char * out_buf, size_t buf_size)
{
  static const char * kNames[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
  };
  int pc = ((midi_note % 12) + 12) % 12;
  int oct = (midi_note / 12) - 1;
  std::snprintf (out_buf, buf_size, "%s%d", kNames[pc], oct);
}

const char *
vocal_tune_scale_name (VocalTuneScale scale)
{
  switch (scale)
    {
    case VT_SCALE_CHROMATIC:
      return "Chromatic";
    case VT_SCALE_MAJOR:
      return "Major";
    case VT_SCALE_MINOR:
      return "Minor";
    case VT_SCALE_HARMONIC_MINOR:
      return "Harmonic Minor";
    case VT_SCALE_MELODIC_MINOR:
      return "Melodic Minor";
    case VT_SCALE_PENTATONIC:
      return "Pentatonic";
    case VT_SCALE_BLUES:
      return "Blues";
    case VT_SCALE_SYNC_CHORD_TRACK:
      return "Sync Chord Track";
    default:
      return "Chromatic";
    }
}

const char *
vocal_tune_key_name (int key_pc)
{
  static const char * kNames[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
  };
  return kNames[((key_pc % 12) + 12) % 12];
}

} /* extern "C" */
