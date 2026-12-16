// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "zrythm-config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__) && defined(__SSE2__)
#  include <xmmintrin.h>
#endif

#include "actions/mixer_selections_action.h"
#include "actions/tracklist_selections.h"
#include "actions/undo_manager.h"
#include "dsp/channel.h"
#include "dsp/engine.h"
#include "dsp/exporter.h"
#include "dsp/graph.h"
#include "dsp/graph_node.h"
#include "dsp/master_track.h"
#include "dsp/midi_region.h"
#include "dsp/recording_manager.h"
#include "dsp/router.h"
#include "dsp/stretcher.h"
#include "dsp/track.h"
#include "dsp/tracklist.h"
#include "dsp/transport.h"
#include "plugins/carla_discovery.h"
#include "plugins/carla_native_plugin.h"
#include "plugins/plugin.h"
#include "plugins/plugin_descriptor.h"
#include "plugins/plugin_manager.h"
#include "project.h"
#include "project/project_init_flow_manager.h"
#include "settings/plugin_settings.h"
#include "stage2_verify.h"
#include "utils/dsp.h"
#include "utils/file.h"
#include "utils/flags.h"
#include "utils/io.h"
#include "utils/objects.h"
#include "utils/progress_info.h"
#include "utils/string.h"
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
          fprintf (stderr, "STAGE2 FAIL: " fmt "\n", ##__VA_ARGS__); \
          return 1; \
        } \
    } \
  while (0)

static bool s_project_init_ok = false;

static void
project_init_done_cb (bool success, GError * error, void * user_data)
{
  (void) user_data;
  if (!success && error)
    {
      fprintf (stderr, "Project init error: %s\n", error->message);
    }
  s_project_init_ok = success;
}

static PluginDescriptor *
find_vst3_descriptor_by_substr (const char * needle)
{
  for (size_t i = 0; i < PLUGIN_MANAGER->plugin_descriptors->len; i++)
    {
      PluginDescriptor * d =
        g_ptr_array_index (PLUGIN_MANAGER->plugin_descriptors, i);
      if (
        d && d->protocol == Z_PLUGIN_PROTOCOL_VST3 && d->path
        && strstr (d->path, needle))
        {
          return d;
        }
    }
  return NULL;
}

static int
run_vst3_plugin_stress (const PluginDescriptor * descr, const char * label)
{
  printf ("  [Test1] Instantiating VST3: %s (%s)\n", descr->name, descr->path);
  printf (
    "          meta: ins=%d outs=%d uri='%s'\n", descr->num_audio_ins,
    descr->num_audio_outs, descr->uri ? descr->uri : "");

  GError *        err = NULL;
  PluginSetting * setting = plugin_setting_new_default (descr);
  setting->open_with_carla = true;
  setting->bridge_mode = CARLA_BRIDGE_NONE;

  Plugin * pl =
    plugin_new_from_setting (setting, 0, PLUGIN_SLOT_INSERT, 0, &err);
  CHECK (
    pl != NULL, "plugin_new_from_setting failed for %s: %s", label,
    err ? err->message : "unknown");

  int inst_ret = plugin_instantiate (pl, &err);
  CHECK (
    inst_ret == 0 && pl->instantiated && pl->carla != NULL,
    "plugin_instantiate failed for %s: %s", label,
    err ? err->message : "unknown");
  plugin_activate (pl, true);

  /* Allocate port buffers for largest buffer size we will test (2048) */
  const nframes_t buf_sizes[] = { 64, 256, 512, 1024, 2048 };
  const int       blocks_per_size = 50; /* 250 total blocks >= 200 */
  int             total_blocks = 0;
  double          phase = 0.0;
  const double    sr = (double) AUDIO_ENGINE->sample_rate;

  for (size_t bi = 0; bi < G_N_ELEMENTS (buf_sizes); bi++)
    {
      nframes_t nframes = buf_sizes[bi];
      engine_realloc_port_buffers (AUDIO_ENGINE, nframes);
      carla_native_plugin_update_buffer_size_and_sample_rate (pl->carla);

      /* Ensure plugin's own ports have buffers allocated for this block length */
      for (int p = 0; p < pl->num_in_ports; p++)
        {
          Port * port = pl->in_ports[p];
          if (port->id.type == TYPE_AUDIO || port->id.type == TYPE_CV)
            {
              port->buf = g_realloc_n (port->buf, nframes, sizeof (float));
              memset (port->buf, 0, nframes * sizeof (float));
            }
        }
      for (int p = 0; p < pl->num_out_ports; p++)
        {
          Port * port = pl->out_ports[p];
          if (port->id.type == TYPE_AUDIO || port->id.type == TYPE_CV)
            {
              port->buf = g_realloc_n (port->buf, nframes, sizeof (float));
              memset (port->buf, 0, nframes * sizeof (float));
            }
        }

      for (int blk = 0; blk < blocks_per_size; blk++)
        {
          /* Feed clean 440 Hz stereo sine into audio input ports */
          for (size_t p = 0; p < pl->audio_in_ports->len; p++)
            {
              Port * in_port = g_ptr_array_index (pl->audio_in_ports, p);
              for (nframes_t s = 0; s < nframes; s++)
                {
                  in_port->buf[s] =
                    0.25f * sinf ((float) (2.0 * M_PI * 440.0 * (phase + s) / sr));
                }
            }
          phase += (double) nframes;

          EngineProcessTimeInfo tinfo = {
            .g_start_frame = (unsigned_frame_t) (total_blocks * nframes),
            .g_start_frame_w_offset = (unsigned_frame_t) (total_blocks * nframes),
            .local_offset = 0,
            .nframes = nframes,
          };
          carla_native_plugin_process (pl->carla, &tinfo);

          /* Assert 100% finite outputs */
          for (int p = 0; p < pl->num_out_ports; p++)
            {
              Port * out_port = pl->out_ports[p];
              if (out_port->id.type == TYPE_AUDIO && out_port->buf)
                {
                  for (nframes_t s = 0; s < nframes; s++)
                    {
                      CHECK (
                        isfinite (out_port->buf[s]),
                        "%s produced non-finite output at block=%d buf=%u sample=%u",
                        label, total_blocks, nframes, s);
                    }
                }
            }
          total_blocks++;
        }
    }

  /* Save & reload plugin state */
  char * state_dir = g_dir_make_tmp ("katnista_s2_state_XXXXXX", NULL);
  CHECK (state_dir != NULL, "failed creating temp state dir");
  bool saved = carla_native_plugin_save_state (pl->carla, false, state_dir, &err);
  CHECK (
    saved, "carla_native_plugin_save_state failed for %s: %s", label,
    err ? err->message : "unknown");
  char * state_file = g_build_filename (state_dir, CARLA_STATE_FILENAME, NULL);
  CHECK (
    file_exists (state_file), "saved Carla state file missing: %s", state_file);

  bool loaded = carla_native_plugin_load_state (pl->carla, state_file, &err);
  CHECK (
    loaded, "carla_native_plugin_load_state failed for %s: %s", label,
    err ? err->message : "unknown");

  g_free (state_file);
  io_rmdir (state_dir, true);
  g_free (state_dir);

  /* Deactivate & close cleanly */
  plugin_activate (pl, false);
  plugin_free (pl);
  plugin_setting_free (setting);

  printf (
    "  [Test1] PASS %s: %d blocks across 64/256/512/1024/2048 frames, "
    "state save+reload & clean teardown OK\n",
    label, total_blocks);
  return 0;
}

int
stage2_verify_run (void)
{
  printf ("=== Katnista Stage 2 Verification Suite ===\n");

  /* Use isolated memory GSettings so test never mutates user settings */
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);

  ZRYTHM = zrythm_new (NULL, false, true, false);
  ZRYTHM->undo_stack_len = 64;

  GError * err = NULL;
  CHECK (
    zrythm_init_user_dirs_and_files (ZRYTHM, &err),
    "zrythm_init_user_dirs_and_files failed: %s",
    err ? err->message : "unknown");
  zrythm_init_templates (ZRYTHM);

  ZrythmApp ** zapp_ptr = zrythm_app_get ();
  ZrythmApp *  zapp = object_new (ZrythmApp);
  *zapp_ptr = zapp;
  zapp->gtk_thread = g_thread_self ();
  zrythm_app = zapp;
  zrythm_app->samplerate = 48000;
  zrythm_app->buf_size = 256;

  char * proj_dir = g_dir_make_tmp ("katnista_s2_proj_XXXXXX", NULL);
  CHECK (proj_dir != NULL, "failed creating temp project dir");
  ZRYTHM->create_project_path = g_strdup (proj_dir);

  s_project_init_ok = false;
  project_init_flow_manager_load_or_create_default_project (
    NULL, false, project_init_done_cb, NULL);
  CHECK (s_project_init_ok && PROJECT != NULL, "default project init failed");
  SNAP_GRID_TIMELINE->snap_adaptive = false;

  /* --------------------------------------------------------------------
   * Check distro-agnostic plugin search paths
   * -------------------------------------------------------------------- */
  char * vst3_paths = plugin_manager_get_paths_for_protocol_separated (
    PLUGIN_MANAGER, Z_PLUGIN_PROTOCOL_VST3);
  printf ("[Paths] VST3 search paths: %s\n", vst3_paths);
  CHECK (
    vst3_paths && strstr (vst3_paths, ".vst3")
      && strstr (vst3_paths, "/usr/lib/vst3")
      && strstr (vst3_paths, "/usr/lib64/vst3")
      && strstr (vst3_paths, "/usr/lib/x86_64-linux-gnu/vst3"),
    "VST3 paths missing expected distro-agnostic dirs: %s",
    vst3_paths ? vst3_paths : "(null)");
  g_free (vst3_paths);

  /* --------------------------------------------------------------------
   * TEST 1: Relocated Carla Discovery & Real VST3 Hosting
   * -------------------------------------------------------------------- */
  printf ("[Test1] Running Carla VST3 discovery from relocated prefix...\n");
  gchar * vst3_dir = g_build_filename (g_get_home_dir (), ".vst3", NULL);
  g_setenv ("VST3_PATH", vst3_dir, TRUE);
  g_free (vst3_dir);
  z_carla_discovery_start (
    PLUGIN_MANAGER->carla_discovery, BINARY_NATIVE, Z_PLUGIN_PROTOCOL_VST3);
  while (!z_carla_discovery_idle (PLUGIN_MANAGER->carla_discovery))
    {
      g_usleep (5000);
    }
  printf (
    "[Test1] Discovered %u plugin descriptors\n",
    PLUGIN_MANAGER->plugin_descriptors->len);
  CHECK (
    PLUGIN_MANAGER->plugin_descriptors->len >= 2,
    "expected >= 2 discovered VST3 descriptors, got %u",
    PLUGIN_MANAGER->plugin_descriptors->len);

  PluginDescriptor * pitchnet = find_vst3_descriptor_by_substr ("PitchNet.vst3");
  CHECK (pitchnet != NULL, "PitchNet.vst3 not discovered in ~/.vst3");

  PluginDescriptor * second_pl =
    find_vst3_descriptor_by_substr ("IEM/MultiEQ.vst3");
  if (!second_pl)
    second_pl = find_vst3_descriptor_by_substr ("IEM/FdnReverb.vst3");
  if (!second_pl)
    second_pl = find_vst3_descriptor_by_substr ("IEM/");
  if (!second_pl)
    second_pl = find_vst3_descriptor_by_substr ("DragonflyHallReverb.vst3");
  CHECK (second_pl != NULL, "second VST3 effect plugin not discovered");

  if (run_vst3_plugin_stress (pitchnet, "PitchNet.vst3") != 0)
    return 1;
  if (run_vst3_plugin_stress (second_pl, second_pl->name) != 0)
    return 1;

  /* Restore standard 256-frame block length */
  engine_realloc_port_buffers (AUDIO_ENGINE, 256);

  /* --------------------------------------------------------------------
   * TEST 3: SSE2 FTZ/DAZ MXCSR + Master NaN/Inf Guard + Stretcher Safety
   * -------------------------------------------------------------------- */
  printf ("[Test3] Verifying SSE2 FTZ/DAZ, NaN/Inf guard, and Stretcher...\n");
  {
    EngineState t3_state;
    engine_wait_for_pause (AUDIO_ENGINE, &t3_state, false, true);
    /* Re-enable run=1 only for our synchronous single-thread engine_process call
     * while dummy thread is paused? Better: deactivate dummy thread briefly so
     * we have exclusive ownership of engine_process during Test 3. */
    engine_resume (AUDIO_ENGINE, &t3_state);
  }
  engine_activate (AUDIO_ENGINE, false);
  engine_set_run (AUDIO_ENGINE, true);
#if defined(__x86_64__) && defined(__SSE2__)
  /* Clear FTZ/DAZ first so we prove engine_process actually enables them */
  _mm_setcsr (_mm_getcsr () & ~0x8040U);
#endif
  /* Run one audio cycle */
  int proc_ret = engine_process (AUDIO_ENGINE, AUDIO_ENGINE->block_length);
  CHECK (proc_ret == 0, "engine_process returned %d", proc_ret);
#if defined(__x86_64__) && defined(__SSE2__)
  unsigned int mxcsr_after = _mm_getcsr ();
  printf ("  [Test3] MXCSR after engine_process: 0x%04x\n", mxcsr_after);
  CHECK (
    (mxcsr_after & 0x8040U) == 0x8040U,
    "SSE2 FTZ/DAZ bits (0x8040) not set in MXCSR: 0x%x", mxcsr_after);
#endif

  /* Inject NaN, +Inf, -Inf, +99.0f, -99.0f into Master & Monitor outputs and
   * verify engine_post_process sanitizes them cleanly */
  {
    nframes_t nf = AUDIO_ENGINE->block_length;
    CHECK (
      AUDIO_ENGINE->monitor_out && AUDIO_ENGINE->monitor_out->l
        && AUDIO_ENGINE->monitor_out->l->buf && P_MASTER_TRACK
        && P_MASTER_TRACK->channel && P_MASTER_TRACK->channel->stereo_out
        && P_MASTER_TRACK->channel->stereo_out->l->buf,
      "monitor/master buffers missing");
    /* Acquire port_operation_lock before calling engine_post_process */
    zix_sem_wait (&AUDIO_ENGINE->port_operation_lock);
    float * ml = AUDIO_ENGINE->monitor_out->l->buf;
    float * mr = AUDIO_ENGINE->monitor_out->r->buf;
    float * master_l = P_MASTER_TRACK->channel->stereo_out->l->buf;
    float * master_r = P_MASTER_TRACK->channel->stereo_out->r->buf;
    ml[0] = NAN;
    ml[1] = INFINITY;
    ml[2] = -INFINITY;
    ml[3] = 99.0f;
    ml[4] = -99.0f;
    mr[0] = NAN;
    master_l[0] = NAN;
    master_l[1] = INFINITY;
    master_l[2] = -INFINITY;
    master_l[3] = 99.0f;
    master_r[0] = NAN;

    engine_post_process (AUDIO_ENGINE, 0, nf);

    CHECK (ml[0] == 0.0f && ml[1] == 0.0f && ml[2] == 0.0f,
           "monitor_out L NaN/Inf not sanitized to 0.0f");
    CHECK (ml[3] == 4.0f && ml[4] == -4.0f,
           "monitor_out L runaway not clamped to +-4.0f (got %f, %f)",
           ml[3], ml[4]);
    CHECK (mr[0] == 0.0f, "monitor_out R NaN not sanitized");
    CHECK (
      master_l[0] == 0.0f && master_l[1] == 0.0f && master_l[2] == 0.0f
        && master_l[3] == 4.0f && master_r[0] == 0.0f,
      "master stereo_out NaN/Inf/clamp check failed");
    printf ("  [Test3] PASS Master/Monitor NaN/Inf->0.0f & +-4.0f clamp OK\n");
  }
  engine_activate (AUDIO_ENGINE, true);

  /* Stretcher invalid parameter guards + valid offline RubberBand Finer stretch */
  CHECK (
    stretcher_new_rubberband (48000, 2, 0.0, 1.0, false) == NULL,
    "stretcher accepted invalid time_ratio=0");
  CHECK (
    stretcher_new_rubberband (48000, 2, -1.0, 1.0, false) == NULL,
    "stretcher accepted negative time_ratio");
  CHECK (
    stretcher_new_rubberband (48000, 2, 1.0, 0.0, false) == NULL,
    "stretcher accepted invalid pitch_ratio=0");
  {
    Stretcher * st = stretcher_new_rubberband (48000, 2, 1.25, 1.0, false);
    CHECK (st != NULL, "valid offline stretcher creation failed");
    size_t  in_frames = 4096;
    float * in_interleaved = g_new0 (float, in_frames * 2);
    for (size_t i = 0; i < in_frames; i++)
      {
        float v = 0.3f * sinf ((float) (2.0 * M_PI * 440.0 * i / 48000.0));
        in_interleaved[i * 2] = v;
        in_interleaved[i * 2 + 1] = v;
      }
    float * out_interleaved = NULL;
    ssize_t out_frames = stretcher_stretch_interleaved (
      st, in_interleaved, in_frames, &out_interleaved);
    CHECK (
      out_frames > 0 && out_interleaved != NULL,
      "stretcher_stretch_interleaved failed (out_frames=%zd)", out_frames);
    for (ssize_t i = 0; i < out_frames * 2; i++)
      {
        CHECK (
          isfinite (out_interleaved[i]),
          "stretcher produced non-finite sample at %zd", i);
      }
    g_free (out_interleaved);
    g_free (in_interleaved);
    stretcher_free (st);
    printf (
      "  [Test3] PASS Stretcher guard & offline Finer stretch (%zu -> %zd frames)\n",
      in_frames, out_frames);
  }

  /* --------------------------------------------------------------------
   * TEST 2: Project Lifecycle (Tracks + Plugin + Undo/Redo + Save/Reload + WAV Export)
   * -------------------------------------------------------------------- */
  printf ("[Test2] Testing Tracks, Plugin Insert, Undo/Redo, Save/Reload & WAV Export...\n");
  int initial_tracks = TRACKLIST->num_tracks;

  /* Add Audio track + MIDI track */
  CHECK (
    track_create_empty_with_action (TRACK_TYPE_AUDIO, &err),
    "create audio track failed: %s", err ? err->message : "unknown");
  Track * audio_track = TRACKLIST->tracks[TRACKLIST->num_tracks - 1];
  CHECK (audio_track && audio_track->type == TRACK_TYPE_AUDIO, "audio track invalid");

  CHECK (
    track_create_empty_with_action (TRACK_TYPE_MIDI, &err),
    "create midi track failed: %s", err ? err->message : "unknown");
  Track * midi_track = TRACKLIST->tracks[TRACKLIST->num_tracks - 1];
  CHECK (midi_track && midi_track->type == TRACK_TYPE_MIDI, "midi track invalid");
  CHECK (
    TRACKLIST->num_tracks == initial_tracks + 2,
    "expected %d tracks, got %d", initial_tracks + 2, TRACKLIST->num_tracks);

  /* Insert real PitchNet VST3 onto Audio track slot 0 via undoable action */
  {
    PluginSetting * ps = plugin_setting_new_default (pitchnet);
    ps->open_with_carla = true;
    ps->bridge_mode = CARLA_BRIDGE_NONE;
    bool ok = mixer_selections_action_perform_create (
      PLUGIN_SLOT_INSERT, track_get_name_hash (audio_track), 0, ps, 1, &err);
    plugin_setting_free (ps);
    CHECK (
      ok && audio_track->channel && audio_track->channel->inserts[0] != NULL,
      "inserting PitchNet VST3 failed: %s", err ? err->message : "unknown");
  }

  /* Delete MIDI track -> Undo -> Redo -> Undo */
  track_select (midi_track, F_SELECT, F_EXCLUSIVE, F_NO_PUBLISH_EVENTS);
  CHECK (
    tracklist_selections_action_perform_delete (
      TRACKLIST_SELECTIONS, PORT_CONNECTIONS_MGR, &err),
    "delete MIDI track failed: %s", err ? err->message : "unknown");
  CHECK (
    TRACKLIST->num_tracks == initial_tracks + 1,
    "track count after delete mismatch: %d", TRACKLIST->num_tracks);

  CHECK (
    undo_manager_undo (UNDO_MANAGER, &err) == 0,
    "undo delete failed: %s", err ? err->message : "unknown");
  CHECK (
    TRACKLIST->num_tracks == initial_tracks + 2,
    "track count after undo mismatch: %d", TRACKLIST->num_tracks);

  CHECK (
    undo_manager_redo (UNDO_MANAGER, &err) == 0,
    "redo delete failed: %s", err ? err->message : "unknown");
  CHECK (
    TRACKLIST->num_tracks == initial_tracks + 1,
    "track count after redo mismatch: %d", TRACKLIST->num_tracks);

  CHECK (
    undo_manager_undo (UNDO_MANAGER, &err) == 0,
    "second undo failed: %s", err ? err->message : "unknown");
  CHECK (
    TRACKLIST->num_tracks == initial_tracks + 2,
    "track count after second undo mismatch: %d", TRACKLIST->num_tracks);
  printf ("  [Test2] PASS Track Add + VST3 Insert + Delete -> Undo -> Redo -> Undo OK\n");

  /* Save project, close, reload from disk, verify tracks + plugin restored */
  CHECK (
    project_save (PROJECT, PROJECT->dir, F_NOT_BACKUP, false, F_NO_ASYNC, &err),
    "project_save failed: %s", err ? err->message : "unknown");
  char * prj_file = g_build_filename (PROJECT->dir, PROJECT_FILE, NULL);
  CHECK (file_exists (prj_file), "saved project file missing: %s", prj_file);

  object_free_w_func_and_null (project_free, ZRYTHM->project);
  object_free_w_func_and_null (recording_manager_free, ZRYTHM->recording_manager);
  ZRYTHM->recording_manager = recording_manager_new ();

  s_project_init_ok = false;
  project_init_flow_manager_load_or_create_default_project (
    prj_file, false, project_init_done_cb, NULL);
  g_free (prj_file);
  CHECK (
    s_project_init_ok && PROJECT != NULL,
    "project reload from disk failed");
  CHECK (
    TRACKLIST->num_tracks == initial_tracks + 2,
    "reloaded track count mismatch: expected %d, got %d",
    initial_tracks + 2, TRACKLIST->num_tracks);

  bool found_pitchnet = false;
  for (int i = 0; i < TRACKLIST->num_tracks; i++)
    {
      Track * t = TRACKLIST->tracks[i];
      if (
        t->channel && t->channel->inserts[0]
        && t->channel->inserts[0]->instantiated
        && t->channel->inserts[0]->setting
        && t->channel->inserts[0]->setting->descr
        && strstr (t->channel->inserts[0]->setting->descr->name, "PitchNet"))
        {
          found_pitchnet = true;
          break;
        }
    }
  CHECK (found_pitchnet, "reloaded project missing instantiated PitchNet plugin");
  printf ("  [Test2] PASS Project Save -> Close -> Reload restored tracks & PitchNet VST3\n");

  /* Offline WAV Export */
  char * wav_path =
    g_build_filename (g_get_tmp_dir (), "katnista_stage2_export.wav", NULL);
  g_unlink (wav_path);
  {
    ExportSettings * settings = export_settings_new ();
    settings->format = EXPORT_FORMAT_WAV;
    settings->artist = g_strdup ("Katnista Stage 2");
    settings->title = g_strdup ("Stage 2 Verification");
    settings->genre = g_strdup ("Test");
    settings->depth = BIT_DEPTH_16;
    settings->time_range = TIME_RANGE_LOOP;
    settings->mode = EXPORT_MODE_FULL;
    settings->bounce_with_parents = false;
    settings->file_uri = g_strdup (wav_path);
    tracklist_mark_all_tracks_for_bounce (TRACKLIST, F_NO_BOUNCE);

    EngineState estate;
    GPtrArray * conns = exporter_prepare_tracks_for_export (settings, &estate);
    int         exp_ret = exporter_export (settings);
    exporter_post_export (settings, conns, &estate);
    export_settings_free (settings);
    CHECK (exp_ret == 0, "exporter_export returned %d", exp_ret);
  }

  /* Verify exported WAV header, duration, and 100% finite samples */
  {
    CHECK (file_exists (wav_path), "exported WAV does not exist: %s", wav_path);
    SF_INFO sfinfo;
    memset (&sfinfo, 0, sizeof (sfinfo));
    SNDFILE * sf = sf_open (wav_path, SFM_READ, &sfinfo);
    CHECK (sf != NULL, "libsndfile failed opening exported WAV: %s", wav_path);
    CHECK (
      (sfinfo.format & SF_FORMAT_TYPEMASK) == SF_FORMAT_WAV
        && sfinfo.channels == 2 && sfinfo.samplerate == 48000
        && sfinfo.frames > 48000,
      "unexpected WAV header: format=0x%x ch=%d sr=%d frames=%ld",
      sfinfo.format, sfinfo.channels, sfinfo.samplerate, (long) sfinfo.frames);

    float    chunk[4096];
    sf_count_t total_read = 0;
    sf_count_t n;
    while ((n = sf_readf_float (sf, chunk, 2048)) > 0)
      {
        for (sf_count_t i = 0; i < n * sfinfo.channels; i++)
          {
            CHECK (
              isfinite (chunk[i]),
              "non-finite sample in exported WAV at frame %ld",
              (long) (total_read + i / sfinfo.channels));
          }
        total_read += n;
      }
    sf_close (sf);
    CHECK (
      total_read == sfinfo.frames,
      "WAV frame count mismatch: read %ld vs header %ld",
      (long) total_read, (long) sfinfo.frames);
    printf (
      "  [Test2] PASS Offline WAV Export: %s (%ld frames, %.2fs, %d Hz, %d ch, 0 NaN/Inf)\n",
      wav_path, (long) sfinfo.frames,
      (double) sfinfo.frames / (double) sfinfo.samplerate, sfinfo.samplerate,
      sfinfo.channels);
  }
  g_unlink (wav_path);
  g_free (wav_path);

  /* Clean teardown */
  object_free_w_func_and_null (project_free, ZRYTHM->project);
  if (ZRYTHM->testing_dir)
    {
      io_rmdir (ZRYTHM->testing_dir, true);
    }
  io_rmdir (proj_dir, true);
  g_free (proj_dir);
  object_free_w_func_and_null (zrythm_free, ZRYTHM);
  free (zapp);
  *zapp_ptr = NULL;

  printf ("=== ALL STAGE 2 C VERIFICATION TESTS PASSED ===\n");
  return 0;
}
