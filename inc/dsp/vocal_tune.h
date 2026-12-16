// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file
 *
 * Katnista Vocal Tune — clean-room C++20 pitch & time correction library
 * public C ABI boundary.
 */

#ifndef __DSP_VOCAL_TUNE_H__
#define __DSP_VOCAL_TUNE_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum VocalTuneMode
{
  VOCAL_TUNE_MODE_PITCH_AND_TIME = 0,
  VOCAL_TUNE_MODE_TIME_ONLY = 1,
} VocalTuneMode;

typedef enum VocalTuneEngine
{
  VOCAL_TUNE_ENGINE_R3_FINER = 0,
  VOCAL_TUNE_ENGINE_PSOLA = 1,
} VocalTuneEngine;

typedef enum VocalTuneScale
{
  VT_SCALE_CHROMATIC = 0,
  VT_SCALE_MAJOR = 1,
  VT_SCALE_MINOR = 2,
  VT_SCALE_HARMONIC_MINOR = 3,
  VT_SCALE_MELODIC_MINOR = 4,
  VT_SCALE_PENTATONIC = 5,
  VT_SCALE_BLUES = 6,
  VT_SCALE_SYNC_CHORD_TRACK = 7,
  VT_SCALE_COUNT = 8,
} VocalTuneScale;

typedef enum VocalTuneSnap
{
  VT_SNAP_SCALE = 0,
  VT_SNAP_CHROMATIC = 1,
  VT_SNAP_FREE = 2,
} VocalTuneSnap;

typedef enum VocalTuneAutoAnchors
{
  VT_AUTO_ANCHORS_NONE = 0,
  VT_AUTO_ANCHORS_SINGLE_NOTE = 1,
  VT_AUTO_ANCHORS_ADJACENT_GROUP = 2,
} VocalTuneAutoAnchors;

typedef struct VocalTuneNoteParams
{
  float retune_time_ms;         /**< 0.0 .. 500.0 (default 70.0) */
  float retune_amount_pct;      /**< 0.0 .. 100.0 (default 80.0) */
  float pitch_quantization_pct; /**< 0.0 .. 100.0 (default 100.0) */
  float volume_db;              /**< -40.0 .. +12.0 (default 0.0) */
  float formant_correction_pct; /**< 0.0 .. 100.0 (default 100.0) */
  float formant_shift_st;       /**< -12.0 .. +12.0 (default 0.0) */
  float vibrato_depth_pct;      /**< 0.0 .. 100.0 (default 0.0) */
  float vibrato_rate_hz;        /**< 2.0 .. 8.0 (default 5.0) */
  float vibrato_pre_delay_ms;   /**< 0.0 .. 2000.0 (default 500.0) */
  float vibrato_rate_delay_ms;  /**< 0.0 .. 2000.0 (default 1000.0) */
} VocalTuneNoteParams;

typedef struct VocalTuneNote
{
  uint32_t            id;
  int64_t             start_frame; /**< Source clip frame (inclusive) */
  int64_t             end_frame;   /**< Source clip frame (exclusive) */
  double              avg_orig_midi;
  double              target_midi;
  bool                manually_moved; /**< True if user dragged note -> PQ N/A */
  bool                erased;         /**< True if note correction removed */
  bool                selected;
  VocalTuneNoteParams params;
} VocalTuneNote;

typedef struct VocalTuneAnchor
{
  int64_t source_frame;
  int64_t target_frame;
} VocalTuneAnchor;

typedef struct VocalTuneAnalysisFrame
{
  int64_t center_frame;
  float   orig_midi;      /**< <= 0.0f if unvoiced */
  float   corrected_midi; /**< Live target pitch curve */
  float   confidence;     /**< 0.0 .. 1.0 */
  bool    voiced;
  bool    sibilant;
} VocalTuneAnalysisFrame;

typedef struct VocalTunePreset
{
  char                name[64];
  bool                is_factory;
  VocalTuneNoteParams params;
} VocalTunePreset;

typedef struct VocalTuneUserPrefs
{
  bool                 estimate_key_scale;
  bool                 start_without_correction;
  bool                 start_with_last_preset;
  bool                 follow_playhead;
  VocalTuneAutoAnchors auto_anchors;
  char                 last_preset_name[64];
} VocalTuneUserPrefs;

/**
 * Immutable refcounted rendered audio buffer shared lock-free with RT thread.
 */
typedef struct KatnistaVocalTuneRenderBuffer
{
  float *  ch[2];
  size_t   num_frames;
  uint32_t channels;
  uint32_t sample_rate;
  uint64_t generation;
  int32_t  refcount;
} KatnistaVocalTuneRenderBuffer;

/** Opaque Vocal Tune state owned by an audio ZRegion. */
typedef struct KatnistaVocalTuneState KatnistaVocalTuneState;

/** Default factory parameter sets (matching Manual p.13). */
VocalTuneNoteParams
vocal_tune_params_default (void);
VocalTuneNoteParams
vocal_tune_params_no_correction (void);
VocalTuneNoteParams
vocal_tune_params_smooth (void);
VocalTuneNoteParams
vocal_tune_params_robotic (void);

/** Lifecycle. */
KatnistaVocalTuneState *
vocal_tune_state_new (
  const float * const * src_channels,
  uint32_t              channels,
  size_t                num_frames,
  uint32_t              sample_rate,
  VocalTuneMode         mode);

/**
 * Increments the atomic reference count of a KatnistaVocalTuneState (used
 * safely when Zrythm clones regions for RT playback snapshots) and returns self.
 */
KatnistaVocalTuneState *
vocal_tune_state_ref (KatnistaVocalTuneState * self);

/**
 * Decrements the atomic reference count and destroys the state + background
 * worker + buffers when the last reference is released.
 */
void
vocal_tune_state_free (KatnistaVocalTuneState * self);

/** Updates the source audio snapshot (e.g. after clip reload) and re-analyzes. */
void
vocal_tune_state_set_source (
  KatnistaVocalTuneState * self,
  const float * const *    src_channels,
  uint32_t                 channels,
  size_t                   num_frames,
  uint32_t                 sample_rate);

/** Runs full pitch/sibilance analysis & note segmentation (synchronous). */
void
vocal_tune_analyze (KatnistaVocalTuneState * self);

/** Re-segments notes using current note_sensitivity without re-running pYIN. */
void
vocal_tune_resegment (KatnistaVocalTuneState * self);

/** Re-runs automatic Krumhansl-Schmuckler key & scale estimation. */
void
vocal_tune_detect_key_scale (KatnistaVocalTuneState * self);

/** Recomputes live corrected_midi curve for all analysis frames (fast, UI-thread safe). */
void
vocal_tune_recompute_pitch_curve (KatnistaVocalTuneState * self);

/** Synchronous full render (used for offline export, Commit to Clip, & verification). */
bool
vocal_tune_render_sync (KatnistaVocalTuneState * self);

/** Schedules coalesced background render on worker thread (UI-thread safe). */
void
vocal_tune_request_render_async (KatnistaVocalTuneState * self);

/** Waits until any pending background render completes. */
void
vocal_tune_wait_render (KatnistaVocalTuneState * self);

/**
 * Lock-free RT-safe acquisition of the latest published render buffer.
 * Returns NULL if Vocal Tune is bypassed/inactive or not yet rendered.
 * Caller MUST balance every non-NULL return with vocal_tune_release_render_buffer_rt().
 */
KatnistaVocalTuneRenderBuffer *
vocal_tune_acquire_render_buffer_rt (KatnistaVocalTuneState * self);

void
vocal_tune_release_render_buffer_rt (KatnistaVocalTuneRenderBuffer * buf);

/* --- Global state getters & setters --- */

bool
vocal_tune_get_active (const KatnistaVocalTuneState * self);
void
vocal_tune_set_active (KatnistaVocalTuneState * self, bool active);

VocalTuneMode
vocal_tune_get_mode (const KatnistaVocalTuneState * self);
void
vocal_tune_set_mode (KatnistaVocalTuneState * self, VocalTuneMode mode);

VocalTuneEngine
vocal_tune_get_engine (const KatnistaVocalTuneState * self);
void
vocal_tune_set_engine (KatnistaVocalTuneState * self, VocalTuneEngine engine);

bool
vocal_tune_get_sibilance_protect (const KatnistaVocalTuneState * self);
void
vocal_tune_set_sibilance_protect (KatnistaVocalTuneState * self, bool enable);

int
vocal_tune_get_note_sensitivity (const KatnistaVocalTuneState * self);
void
vocal_tune_set_note_sensitivity (KatnistaVocalTuneState * self, int sensitivity);

int
vocal_tune_get_key (const KatnistaVocalTuneState * self); /**< 0=C .. 11=B */
void
vocal_tune_set_key (KatnistaVocalTuneState * self, int key_pc);

VocalTuneScale
vocal_tune_get_scale (const KatnistaVocalTuneState * self);
void
vocal_tune_set_scale (KatnistaVocalTuneState * self, VocalTuneScale scale);

/** Sets effective key/scale pushed from Chord Track when scale == VT_SCALE_SYNC_CHORD_TRACK. */
void
vocal_tune_set_chord_track_scale (
  KatnistaVocalTuneState * self,
  int                      key_pc,
  VocalTuneScale           effective_scale);

VocalTuneSnap
vocal_tune_get_snap (const KatnistaVocalTuneState * self);
void
vocal_tune_set_snap (KatnistaVocalTuneState * self, VocalTuneSnap snap);

VocalTuneAutoAnchors
vocal_tune_get_auto_anchors (const KatnistaVocalTuneState * self);
void
vocal_tune_set_auto_anchors (
  KatnistaVocalTuneState * self,
  VocalTuneAutoAnchors     mode);

float
vocal_tune_get_global_volume_db (const KatnistaVocalTuneState * self);
void
vocal_tune_set_global_volume_db (KatnistaVocalTuneState * self, float db);

size_t
vocal_tune_get_source_frames (const KatnistaVocalTuneState * self);
uint32_t
vocal_tune_get_channels (const KatnistaVocalTuneState * self);
uint32_t
vocal_tune_get_sample_rate (const KatnistaVocalTuneState * self);
uint32_t
vocal_tune_get_hop_size (const KatnistaVocalTuneState * self);

/** Source audio read-only access for waveform rendering. */
const float *
vocal_tune_get_source_channel (
  const KatnistaVocalTuneState * self,
  uint32_t                       ch);

/* --- Analysis frames & notes access --- */

size_t
vocal_tune_get_analysis_frame_count (const KatnistaVocalTuneState * self);
const VocalTuneAnalysisFrame *
vocal_tune_get_analysis_frames (const KatnistaVocalTuneState * self);

size_t
vocal_tune_get_note_count (const KatnistaVocalTuneState * self);
const VocalTuneNote *
vocal_tune_get_notes (const KatnistaVocalTuneState * self);

/** Selection & editing operations (all push onto unlimited undo stack). */
void
vocal_tune_push_undo_snapshot (KatnistaVocalTuneState * self);

bool
vocal_tune_can_undo (const KatnistaVocalTuneState * self);
bool
vocal_tune_can_redo (const KatnistaVocalTuneState * self);
bool
vocal_tune_undo (KatnistaVocalTuneState * self);
bool
vocal_tune_redo (KatnistaVocalTuneState * self);
void
vocal_tune_clear_undo (KatnistaVocalTuneState * self);

void
vocal_tune_select_all (KatnistaVocalTuneState * self, bool select);
void
vocal_tune_select_note (
  KatnistaVocalTuneState * self,
  size_t                   index,
  bool                     additive);
void
vocal_tune_select_notes_in_rect (
  KatnistaVocalTuneState * self,
  int64_t                  start_target_frame,
  int64_t                  end_target_frame,
  double                   min_midi,
  double                   max_midi,
  bool                     additive);

/** Returns number of selected notes; if 0, parameter edits apply to ALL notes. */
size_t
vocal_tune_get_selected_note_count (const KatnistaVocalTuneState * self);

/** Gets displayed parameters (selected note(s) average or global defaults). */
VocalTuneNoteParams
vocal_tune_get_active_params (
  const KatnistaVocalTuneState * self,
  bool *                         out_pq_applicable);

/** Applies parameter change to selected notes (or all notes if none selected). */
void
vocal_tune_apply_params_to_selection (
  KatnistaVocalTuneState *    self,
  const VocalTuneNoteParams * params,
  bool                        record_undo);

/** Applies a single parameter field to selected notes (or all if none selected). */
typedef enum VocalTuneParamField
{
  VT_PARAM_RETUNE_TIME = 0,
  VT_PARAM_RETUNE_AMOUNT,
  VT_PARAM_PITCH_QUANTIZATION,
  VT_PARAM_VOLUME_DB,
  VT_PARAM_FORMANT_CORRECTION,
  VT_PARAM_FORMANT_SHIFT,
  VT_PARAM_VIBRATO_DEPTH,
  VT_PARAM_VIBRATO_RATE,
  VT_PARAM_VIBRATO_PRE_DELAY,
  VT_PARAM_VIBRATO_RATE_DELAY,
} VocalTuneParamField;

void
vocal_tune_set_param_field (
  KatnistaVocalTuneState * self,
  VocalTuneParamField      field,
  float                    value,
  bool                     record_undo);

/** Transposes selected notes by delta_semitones, respecting Snap To setting. */
void
vocal_tune_transpose_selected_notes (
  KatnistaVocalTuneState * self,
  double                   delta_semitones,
  bool                     record_undo);

/** Splits note at index at target_frame into two independent notes. */
bool
vocal_tune_split_note (
  KatnistaVocalTuneState * self,
  size_t                   note_index,
  int64_t                  split_target_frame);

/** Marks note at index as erased (pitch correction bypassed over its span). */
bool
vocal_tune_erase_note (KatnistaVocalTuneState * self, size_t note_index);

/** Resets all note edits, splits, erasures & anchors back to initial analysis (clears undo). */
void
vocal_tune_reset_note_data (KatnistaVocalTuneState * self);

/** Re-quantizes all non-manually-moved notes to the current key/scale. */
void
vocal_tune_requantize_notes (KatnistaVocalTuneState * self);

/** Checks if a pitch class (0..11) is in the active key/scale. */
bool
vocal_tune_is_pitch_class_in_scale (
  const KatnistaVocalTuneState * self,
  int                            pitch_class);

/** Quantizes a fractional MIDI value to the nearest scale/chromatic note. */
double
vocal_tune_quantize_midi (
  const KatnistaVocalTuneState * self,
  double                         midi_note);

/* --- Anchor / Stretch-Point Timing Map --- */

size_t
vocal_tune_get_anchor_count (const KatnistaVocalTuneState * self);
const VocalTuneAnchor *
vocal_tune_get_anchors (const KatnistaVocalTuneState * self);

/** Adds anchor at target_frame (applies Auto-Anchors policy). Returns index or -1. */
int
vocal_tune_add_anchor_at_target (
  KatnistaVocalTuneState * self,
  int64_t                  target_frame);

/** Adds an exact (source_frame, target_frame) anchor directly (no auto-anchors). */
int
vocal_tune_add_anchor_exact (
  KatnistaVocalTuneState * self,
  int64_t                  source_frame,
  int64_t                  target_frame);

/** Moves anchor at index to new_target_frame, clamping adjacent segments to [0.33, 3.00]. */
bool
vocal_tune_move_anchor (
  KatnistaVocalTuneState * self,
  size_t                   anchor_index,
  int64_t                  new_target_frame,
  bool                     record_undo);

/** Removes anchor at index. */
bool
vocal_tune_remove_anchor (KatnistaVocalTuneState * self, size_t anchor_index);

/** Removes all anchors (restoring 1:1 timing). */
void
vocal_tune_clear_anchors (KatnistaVocalTuneState * self);

/** Returns stretch ratio (output_len / source_len) of segment to the right of anchor_index (or -1 for clip start). */
double
vocal_tune_get_segment_stretch_ratio (
  const KatnistaVocalTuneState * self,
  int                            anchor_index);

/** Frame mapping helpers between source clip frames and warped target timeline frames. */
int64_t
vocal_tune_source_to_target_frame (
  const KatnistaVocalTuneState * self,
  int64_t                        source_frame);

int64_t
vocal_tune_target_to_source_frame (
  const KatnistaVocalTuneState * self,
  int64_t                        target_frame);

/* --- Persistence & Presets (yyjson) --- */

/** Saves/loads full Vocal Tune state to/from a JSON sidecar file. */
bool
vocal_tune_save_json_file (
  const KatnistaVocalTuneState * self,
  const char *                   filepath);

bool
vocal_tune_load_json_file (
  KatnistaVocalTuneState * self,
  const char *             filepath);

/** Preset & user-preference management (~/.local/share/katnista/vocal_tune_presets.json). */
void
vocal_tune_prefs_load (
  const char *         filepath,
  VocalTuneUserPrefs * out_prefs,
  VocalTunePreset **   out_presets,
  size_t *             out_count);

bool
vocal_tune_prefs_save (
  const char *               filepath,
  const VocalTuneUserPrefs * prefs,
  const VocalTunePreset *    presets,
  size_t                     count);

void
vocal_tune_presets_free (VocalTunePreset * presets);

/** Helper to get default presets JSON path (~/.local/share/katnista/vocal_tune_presets.json). */
char *
vocal_tune_default_presets_path (void);

/** Applies a named preset to selected notes (or all notes if none selected). */
void
vocal_tune_apply_preset (
  KatnistaVocalTuneState * self,
  const VocalTunePreset *  preset);

/** Formats MIDI note number to string (e.g. 69 -> "A4", 38 -> "D2"). */
void
vocal_tune_midi_to_name (int midi_note, char * out_buf, size_t buf_size);

/** Scale display names. */
const char *
vocal_tune_scale_name (VocalTuneScale scale);

const char *
vocal_tune_key_name (int key_pc);

#ifdef __cplusplus
}
#endif

#endif /* __DSP_VOCAL_TUNE_H__ */
