// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "zrythm-config.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/audio_region.h"
#include "dsp/chord_track.h"
#include "dsp/clip.h"
#include "dsp/engine.h"
#include "dsp/midi_note.h"
#include "dsp/midi_region.h"
#include "dsp/pool.h"
#include "dsp/position.h"
#include "dsp/region.h"
#include "dsp/scale.h"
#include "dsp/scale_object.h"
#include "dsp/track.h"
#include "dsp/track_lane.h"
#include "dsp/tracklist.h"
#include "dsp/vocal_tune.h"
#include "dsp/vocal_tune_integration.h"
#include "project.h"
#include "utils/flags.h"
#include "utils/io.h"
#include "utils/objects.h"
#include "zrythm.h"

#include <glib.h>

static VocalTuneScale
map_musical_scale_type (MusicalScaleType st)
{
  switch (st)
    {
    case SCALE_MAJOR:
    case SCALE_IONIAN:
      return VT_SCALE_MAJOR;
    case SCALE_MINOR:
    case SCALE_AEOLIAN:
      return VT_SCALE_MINOR;
    case SCALE_HARMONIC_MINOR:
      return VT_SCALE_HARMONIC_MINOR;
    case SCALE_MELODIC_MINOR:
      return VT_SCALE_MELODIC_MINOR;
    case SCALE_MAJOR_PENTATONIC:
    case SCALE_MINOR_PENTATONIC:
      return VT_SCALE_PENTATONIC;
    case SCALE_BLUES:
      return VT_SCALE_BLUES;
    default:
      return VT_SCALE_CHROMATIC;
    }
}

static char *
make_region_sidecar_filename (const ZRegion * r)
{
  return g_strdup_printf (
    "%u_%d_%d_%d.json", r->id.track_name_hash, r->id.lane_pos, r->id.idx,
    r->pool_id);
}

static void
refresh_track_playback_snapshots (Track * tr)
{
  if (!tr || !PROJECT || !AUDIO_ENGINE)
    return;
  EngineState estate;
  bool        paused = false;
  if (AUDIO_ENGINE->activated && engine_get_run (AUDIO_ENGINE))
    {
      engine_wait_for_pause (AUDIO_ENGINE, &estate, false, true);
      paused = true;
    }
  if (g_atomic_int_get (&AUDIO_ENGINE->run) == 0)
    {
      track_set_caches (tr, CACHE_TYPE_PLAYBACK_SNAPSHOTS);
    }
  if (paused)
    {
      engine_resume (AUDIO_ENGINE, &estate);
    }
}

signed_frame_t
katnista_vocal_tune_region_local_to_source (
  const ZRegion * region,
  signed_frame_t  local_frames)
{
  g_return_val_if_fail (region, 0);
  return region_timeline_frames_to_local (
    region, (signed_frame_t) region->base.pos.frames + local_frames, true);
}

signed_frame_t
katnista_vocal_tune_source_to_region_local (
  const ZRegion * region,
  signed_frame_t  source_frame)
{
  g_return_val_if_fail (region, 0);
  const signed_frame_t clip_start = region->base.clip_start_pos.frames;
  return source_frame - clip_start;
}


KatnistaVocalTuneState *
katnista_vocal_tune_get_or_create_for_region (
  ZRegion *     region,
  VocalTuneMode initial_mode)
{
  g_return_val_if_fail (
    region && region->id.type == REGION_TYPE_AUDIO, NULL);

  if (region->vocal_tune)
    {
      return region->vocal_tune;
    }

  AudioClip * clip = audio_region_get_clip (region);
  g_return_val_if_fail (clip && clip->num_frames > 0 && clip->ch_frames[0], NULL);

  const float * ch_ptrs[2] = {
    clip->ch_frames[0],
    (clip->channels >= 2 && clip->ch_frames[1])
      ? clip->ch_frames[1]
      : clip->ch_frames[0],
  };
  uint32_t sr =
    (AUDIO_ENGINE && AUDIO_ENGINE->sample_rate > 0)
      ? (uint32_t) AUDIO_ENGINE->sample_rate
      : 48000u;

  KatnistaVocalTuneState * st = vocal_tune_state_new (
    ch_ptrs, (uint32_t) clip->channels, (size_t) clip->num_frames, sr,
    initial_mode);
  if (!st)
    return NULL;

  /* Load user preferences & apply defaults */
  char *             prefs_path = vocal_tune_default_presets_path ();
  VocalTuneUserPrefs prefs;
  VocalTunePreset *  presets = NULL;
  size_t             num_presets = 0;
  vocal_tune_prefs_load (prefs_path, &prefs, &presets, &num_presets);
  g_free (prefs_path);

  vocal_tune_set_auto_anchors (st, prefs.auto_anchors);

  vocal_tune_analyze (st);

  if (initial_mode == VOCAL_TUNE_MODE_PITCH_AND_TIME && prefs.estimate_key_scale)
    {
      vocal_tune_detect_key_scale (st);
    }

  if (prefs.start_without_correction)
    {
      VocalTuneNoteParams nc = vocal_tune_params_no_correction ();
      vocal_tune_apply_params_to_selection (st, &nc, false);
    }
  else if (prefs.start_with_last_preset && presets && num_presets > 0)
    {
      for (size_t i = 0; i < num_presets; i++)
        {
          if (strcmp (presets[i].name, prefs.last_preset_name) == 0)
            {
              vocal_tune_apply_params_to_selection (st, &presets[i].params, false);
              break;
            }
        }
    }

  vocal_tune_presets_free (presets);
  vocal_tune_clear_undo (st);
  /* Render asynchronously on background worker so opening a 2-5 min vocal stem
   * never blocks the GTK main thread; playback falls back to source audio until ready. */
  vocal_tune_request_render_async (st);

  region->vocal_tune = st;
  Track * tr = arranger_object_get_track ((ArrangerObject *) region);
  if (tr)
    refresh_track_playback_snapshots (tr);
  return st;
}

void
katnista_vocal_tune_remove_from_region (ZRegion * region)
{
  if (!region || !region->vocal_tune)
    return;

  EngineState estate;
  bool        paused = false;
  if (PROJECT && AUDIO_ENGINE && AUDIO_ENGINE->activated && engine_get_run (AUDIO_ENGINE))
    {
      engine_wait_for_pause (AUDIO_ENGINE, &estate, false, true);
      paused = true;
    }

  KatnistaVocalTuneState * st = region->vocal_tune;
  region->vocal_tune = NULL;
  vocal_tune_state_free (st);

  if (paused)
    {
      engine_resume (AUDIO_ENGINE, &estate);
    }
}

void
katnista_vocal_tune_sync_chord_track (ZRegion * region)
{
  if (!region || !region->vocal_tune || !P_CHORD_TRACK)
    return;

  ScaleObject * so =
    chord_track_get_scale_at_pos (P_CHORD_TRACK, &region->base.pos);
  if (!so && P_CHORD_TRACK->num_scales > 0)
    {
      so = P_CHORD_TRACK->scales[0];
    }

  if (so && so->scale)
    {
      int            key_pc = ((int) so->scale->root_key % 12 + 12) % 12;
      VocalTuneScale vt_scale = map_musical_scale_type (so->scale->type);
      vocal_tune_set_chord_track_scale (region->vocal_tune, key_pc, vt_scale);
    }
  else
    {
      vocal_tune_set_chord_track_scale (
        region->vocal_tune, 0, VT_SCALE_CHROMATIC);
    }
}

bool
katnista_vocal_tune_export_as_midi (ZRegion * region, GError ** error)
{
  g_return_val_if_fail (
    region && region->id.type == REGION_TYPE_AUDIO && region->vocal_tune,
    false);

  Track * midi_track =
    track_create_empty_with_action (TRACK_TYPE_MIDI, error);
  if (!midi_track)
    return false;

  ZRegion * mr = midi_region_new (
    &region->base.pos, &region->base.end_pos, midi_track->name_hash, 0, 0);
  if (!mr)
    {
      g_set_error_literal (
        error, G_IO_ERROR, G_IO_ERROR_FAILED, "Failed to allocate MIDI region");
      return false;
    }

  bool added = track_add_region (
    midi_track, mr, NULL, 0, F_GEN_NAME, F_NO_PUBLISH_EVENTS, error);
  if (!added)
    return false;

  const size_t          n_notes = vocal_tune_get_note_count (region->vocal_tune);
  const VocalTuneNote * notes = vocal_tune_get_notes (region->vocal_tune);
  for (size_t i = 0; i < n_notes; i++)
    {
      if (notes[i].erased)
        continue;

      int64_t t_start = vocal_tune_source_to_target_frame (
        region->vocal_tune, notes[i].start_frame);
      int64_t t_end = vocal_tune_source_to_target_frame (
        region->vocal_tune, notes[i].end_frame);
      if (t_end <= t_start)
        continue;

      /* Convert source-clip frames to region-local frames (respects clip_start). */
      signed_frame_t local_start =
        katnista_vocal_tune_source_to_region_local (region, (signed_frame_t) t_start);
      signed_frame_t local_end =
        katnista_vocal_tune_source_to_region_local (region, (signed_frame_t) t_end);
      if (local_end <= 0)
        continue;
      if (local_start < 0)
        local_start = 0;
      if (local_end <= local_start)
        continue;

      Position p_start, p_end;
      position_from_frames (&p_start, local_start);
      position_from_frames (&p_end, local_end);

      int pitch = (int) llround (notes[i].target_midi);
      if (pitch < 0)
        pitch = 0;
      if (pitch > 127)
        pitch = 127;

      /* Map volume_db (-40..+12 dB) to MIDI velocity (1..127; 0 dB -> 100) */
      double vel_d = 100.0 + (double) notes[i].params.volume_db * 2.25;
      if (vel_d < 1.0)
        vel_d = 1.0;
      if (vel_d > 127.0)
        vel_d = 127.0;

      MidiNote * mn = midi_note_new (
        &mr->id, &p_start, &p_end, (uint8_t) pitch, (uint8_t) llround (vel_d));
      midi_region_add_midi_note (mr, mn, F_NO_PUBLISH_EVENTS);
    }

  return true;
}

bool
katnista_vocal_tune_commit_to_clip (ZRegion * region, GError ** error)
{
  g_return_val_if_fail (
    region && region->id.type == REGION_TYPE_AUDIO && region->vocal_tune,
    false);

  AudioClip * orig_clip = audio_region_get_clip (region);
  g_return_val_if_fail (orig_clip, false);

  if (!vocal_tune_render_sync (region->vocal_tune))
    {
      g_set_error_literal (
        error, G_IO_ERROR, G_IO_ERROR_FAILED,
        "Vocal Tune render failed before Commit to Clip");
      return false;
    }

  KatnistaVocalTuneRenderBuffer * buf =
    vocal_tune_acquire_render_buffer_rt (region->vocal_tune);
  if (!buf || buf->num_frames == 0 || !buf->ch[0])
    {
      if (buf)
        vocal_tune_release_render_buffer_rt (buf);
      g_set_error_literal (
        error, G_IO_ERROR, G_IO_ERROR_FAILED,
        "No rendered Vocal Tune buffer available");
      return false;
    }

  const channels_t ch = (channels_t) buf->channels;
  const size_t     nf = buf->num_frames;
  float *          interleaved = g_new0 (float, nf * ch);
  for (size_t i = 0; i < nf; i++)
    {
      interleaved[i * ch] = buf->ch[0][i];
      if (ch == 2)
        {
          interleaved[i * ch + 1] = buf->ch[1] ? buf->ch[1][i] : buf->ch[0][i];
        }
    }
  vocal_tune_release_render_buffer_rt (buf);

  char * new_name = g_strdup_printf (
    "%s (Vocal Tune)", orig_clip->name ? orig_clip->name : "Clip");
  AudioClip * new_clip = audio_clip_new_from_float_array (
    interleaved, (unsigned_frame_t) nf, ch, orig_clip->bit_depth, new_name);
  g_free (new_name);
  g_free (interleaved);

  if (!new_clip)
    {
      g_set_error_literal (
        error, G_IO_ERROR, G_IO_ERROR_FAILED,
        "Failed to allocate committed AudioClip");
      return false;
    }
  new_clip->bpm = orig_clip->bpm;

  int new_pool_id = audio_pool_add_clip (AUDIO_POOL, new_clip);
  if (new_pool_id < 0)
    {
      audio_clip_free (new_clip);
      g_set_error_literal (
        error, G_IO_ERROR, G_IO_ERROR_FAILED,
        "Failed to register committed AudioClip in AUDIO_POOL");
      return false;
    }

  if (PROJECT && PROJECT->dir && PROJECT->dir[0] != '\0')
    {
      GError * write_err = NULL;
      if (!audio_clip_write_to_pool (new_clip, false, F_NOT_BACKUP, &write_err))
        {
          g_warning (
            "Commit to Clip pool write warning: %s",
            write_err ? write_err->message : "unknown");
          g_clear_error (&write_err);
        }
    }

  EngineState estate;
  bool        paused = false;
  if (PROJECT && AUDIO_ENGINE && AUDIO_ENGINE->activated && engine_get_run (AUDIO_ENGINE))
    {
      engine_wait_for_pause (AUDIO_ENGINE, &estate, false, true);
      paused = true;
    }

  region->pool_id = new_pool_id;
  region->read_from_pool = true;
  KatnistaVocalTuneState * old_vt = region->vocal_tune;
  region->vocal_tune = NULL;
  vocal_tune_state_free (old_vt);

  Track * tr = arranger_object_get_track ((ArrangerObject *) region);
  if (tr && g_atomic_int_get (&AUDIO_ENGINE->run) == 0)
    {
      track_set_caches (tr, CACHE_TYPE_PLAYBACK_SNAPSHOTS);
    }

  if (paused)
    {
      engine_resume (AUDIO_ENGINE, &estate);
    }

  return true;
}

void
katnista_vocal_tune_save_project (Project * project, const char * project_dir)
{
  if (!project || !project->tracklist || !project_dir || project_dir[0] == '\0')
    return;

  char * vt_dir = g_build_filename (project_dir, "vocal_tune", NULL);
  bool   any_saved = false;

  for (int ti = 0; ti < project->tracklist->num_tracks; ti++)
    {
      Track * t = project->tracklist->tracks[ti];
      if (!t || t->type != TRACK_TYPE_AUDIO)
        continue;

      for (int li = 0; li < t->num_lanes; li++)
        {
          TrackLane * lane = t->lanes[li];
          if (!lane)
            continue;
          for (int ri = 0; ri < lane->num_regions; ri++)
            {
              ZRegion * r = lane->regions[ri];
              if (!r || r->id.type != REGION_TYPE_AUDIO || !r->vocal_tune)
                continue;

              if (!any_saved)
                {
                  g_mkdir_with_parents (vt_dir, 0755);
                  any_saved = true;
                }
              char * fname = make_region_sidecar_filename (r);
              char * fpath = g_build_filename (vt_dir, fname, NULL);
              if (!vocal_tune_save_json_file (r->vocal_tune, fpath))
                {
                  g_warning ("Failed to save Vocal Tune sidecar: %s", fpath);
                }
              g_free (fpath);
              g_free (fname);
            }
        }
    }

  g_free (vt_dir);
}

void
katnista_vocal_tune_load_project (Project * project, const char * project_dir)
{
  if (!project || !project->tracklist || !project_dir || project_dir[0] == '\0')
    return;

  char * vt_dir = g_build_filename (project_dir, "vocal_tune", NULL);
  if (!g_file_test (vt_dir, G_FILE_TEST_IS_DIR))
    {
      g_free (vt_dir);
      return;
    }

  for (int ti = 0; ti < project->tracklist->num_tracks; ti++)
    {
      Track * t = project->tracklist->tracks[ti];
      if (!t || t->type != TRACK_TYPE_AUDIO)
        continue;

      for (int li = 0; li < t->num_lanes; li++)
        {
          TrackLane * lane = t->lanes[li];
          if (!lane)
            continue;
          for (int ri = 0; ri < lane->num_regions; ri++)
            {
              ZRegion * r = lane->regions[ri];
              if (!r || r->id.type != REGION_TYPE_AUDIO)
                continue;

              char * fname = make_region_sidecar_filename (r);
              char * fpath = g_build_filename (vt_dir, fname, NULL);
              if (g_file_test (fpath, G_FILE_TEST_IS_REGULAR))
                {
                  AudioClip * clip = audio_region_get_clip (r);
                  if (clip && clip->num_frames > 0 && clip->ch_frames[0])
                    {
                      const float * ch_ptrs[2] = {
                        clip->ch_frames[0],
                        (clip->channels >= 2 && clip->ch_frames[1])
                          ? clip->ch_frames[1]
                          : clip->ch_frames[0],
                      };
                      uint32_t sr =
                        (project->audio_engine && project->audio_engine->sample_rate > 0)
                          ? (uint32_t) project->audio_engine->sample_rate
                          : 48000u;

                      if (r->vocal_tune)
                        {
                          vocal_tune_state_free (r->vocal_tune);
                          r->vocal_tune = NULL;
                        }
                      KatnistaVocalTuneState * st = vocal_tune_state_new (
                        ch_ptrs, (uint32_t) clip->channels,
                        (size_t) clip->num_frames, sr,
                        VOCAL_TUNE_MODE_PITCH_AND_TIME);
                      if (st)
                        {
                          vocal_tune_analyze (st);
                          if (vocal_tune_load_json_file (st, fpath))
                            {
                              vocal_tune_render_sync (st);
                              r->vocal_tune = st;
                              refresh_track_playback_snapshots (t);
                            }
                          else
                            {
                              vocal_tune_state_free (st);
                            }
                        }
                    }
                }
              g_free (fpath);
              g_free (fname);
            }
        }
    }

  g_free (vt_dir);
}
