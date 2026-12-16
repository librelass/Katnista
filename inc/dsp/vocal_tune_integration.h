// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#ifndef __DSP_VOCAL_TUNE_INTEGRATION_H__
#define __DSP_VOCAL_TUNE_INTEGRATION_H__

#include <stdbool.h>
#include <glib.h>

#include "dsp/vocal_tune.h"

typedef struct ZRegion ZRegion;
typedef struct Project Project;

/**
 * Ensures an audio ZRegion has a KatnistaVocalTuneState initialized and
 * analyzed, applying saved user preferences (Estimate Key/Scale, Start
 * Without Correction, Start With Last Preset, Auto-Anchors).
 */
KatnistaVocalTuneState *
katnista_vocal_tune_get_or_create_for_region (
  ZRegion *     region,
  VocalTuneMode initial_mode);

/**
 * Removes Vocal Tune correction completely from an audio region (irreversible).
 */
void
katnista_vocal_tune_remove_from_region (ZRegion * region);

/**
 * Pulls active key & scale from Katnista's Chord/Scale track at region start.
 */
void
katnista_vocal_tune_sync_chord_track (ZRegion * region);

/**
 * Exports current non-erased Vocal Tune notes to a newly created MIDI track +
 * MIDI region aligned to the audio clip's timeline position.
 */
bool
katnista_vocal_tune_export_as_midi (ZRegion * region, GError ** error);

/**
 * Bounces non-destructive Vocal Tune audio into a newly duplicated clip in
 * AUDIO_POOL and switches this region to it cleanly (original clip untouched).
 */
bool
katnista_vocal_tune_commit_to_clip (ZRegion * region, GError ** error);

/**
 * Saves all audio regions' Vocal Tune JSON sidecars into <project_dir>/vocal_tune/.
 */
void
katnista_vocal_tune_save_project (Project * project, const char * project_dir);

/**
 * Map a region-local frame offset (0 = region start on timeline) to the
 * corresponding source-clip frame, respecting clip_start and loop
 * normalization. This is the frame index into the audio clip / Vocal Tune
 * state.
 */
signed_frame_t
katnista_vocal_tune_region_local_to_source (
  const ZRegion * region,
  signed_frame_t  local_frames);

/**
 * Inverse mapping for the primary (non-looped) visible window: maps a
 * source-clip frame back to a region-local frame offset.
 */
signed_frame_t
katnista_vocal_tune_source_to_region_local (
  const ZRegion * region,
  signed_frame_t  source_frame);

/**
 * Loads any matching Vocal Tune JSON sidecars from <project_dir>/vocal_tune/
 * and renders their buffers cleanly.
 */
void
katnista_vocal_tune_load_project (Project * project, const char * project_dir);

#endif /* __DSP_VOCAL_TUNE_INTEGRATION_H__ */
