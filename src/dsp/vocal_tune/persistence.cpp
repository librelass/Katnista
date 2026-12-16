// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "vt_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <glib.h>
#include <string>
#include <vector>
#include <yyjson.h>

namespace
{

void
add_params_to_obj (
  yyjson_mut_doc *            doc,
  yyjson_mut_val *            obj,
  const VocalTuneNoteParams & p)
{
  yyjson_mut_obj_add_real (doc, obj, "retune_time_ms", p.retune_time_ms);
  yyjson_mut_obj_add_real (doc, obj, "retune_amount_pct", p.retune_amount_pct);
  yyjson_mut_obj_add_real (doc, obj, "pitch_quantization_pct", p.pitch_quantization_pct);
  yyjson_mut_obj_add_real (doc, obj, "volume_db", p.volume_db);
  yyjson_mut_obj_add_real (doc, obj, "formant_correction_pct", p.formant_correction_pct);
  yyjson_mut_obj_add_real (doc, obj, "formant_shift_st", p.formant_shift_st);
  yyjson_mut_obj_add_real (doc, obj, "vibrato_depth_pct", p.vibrato_depth_pct);
  yyjson_mut_obj_add_real (doc, obj, "vibrato_rate_hz", p.vibrato_rate_hz);
  yyjson_mut_obj_add_real (doc, obj, "vibrato_pre_delay_ms", p.vibrato_pre_delay_ms);
  yyjson_mut_obj_add_real (doc, obj, "vibrato_rate_delay_ms", p.vibrato_rate_delay_ms);
}

double
get_num (yyjson_val * obj, const char * key, double def_val)
{
  yyjson_val * v = yyjson_obj_get (obj, key);
  if (!v)
    return def_val;
  if (yyjson_is_real (v))
    return yyjson_get_real (v);
  if (yyjson_is_int (v))
    return static_cast<double> (yyjson_get_sint (v));
  return def_val;
}

int64_t
get_i64 (yyjson_val * obj, const char * key, int64_t def_val)
{
  yyjson_val * v = yyjson_obj_get (obj, key);
  if (!v)
    return def_val;
  if (yyjson_is_int (v))
    return yyjson_get_sint (v);
  if (yyjson_is_real (v))
    return static_cast<int64_t> (yyjson_get_real (v));
  return def_val;
}

bool
get_bool (yyjson_val * obj, const char * key, bool def_val)
{
  yyjson_val * v = yyjson_obj_get (obj, key);
  if (!v || !yyjson_is_bool (v))
    return def_val;
  return yyjson_get_bool (v);
}

VocalTuneNoteParams
read_params_from_obj (yyjson_val * obj, const VocalTuneNoteParams & def_p)
{
  VocalTuneNoteParams p = def_p;
  if (!obj || !yyjson_is_obj (obj))
    return p;
  p.retune_time_ms = static_cast<float> (
    std::clamp (get_num (obj, "retune_time_ms", def_p.retune_time_ms), 0.0, 500.0));
  p.retune_amount_pct = static_cast<float> (
    std::clamp (get_num (obj, "retune_amount_pct", def_p.retune_amount_pct), 0.0, 100.0));
  p.pitch_quantization_pct = static_cast<float> (std::clamp (
    get_num (obj, "pitch_quantization_pct", def_p.pitch_quantization_pct), 0.0, 100.0));
  p.volume_db = static_cast<float> (
    std::clamp (get_num (obj, "volume_db", def_p.volume_db), -40.0, 12.0));
  p.formant_correction_pct = static_cast<float> (std::clamp (
    get_num (obj, "formant_correction_pct", def_p.formant_correction_pct), 0.0, 100.0));
  p.formant_shift_st = static_cast<float> (
    std::clamp (get_num (obj, "formant_shift_st", def_p.formant_shift_st), -12.0, 12.0));
  p.vibrato_depth_pct = static_cast<float> (
    std::clamp (get_num (obj, "vibrato_depth_pct", def_p.vibrato_depth_pct), 0.0, 100.0));
  p.vibrato_rate_hz = static_cast<float> (
    std::clamp (get_num (obj, "vibrato_rate_hz", def_p.vibrato_rate_hz), 2.0, 8.0));
  p.vibrato_pre_delay_ms = static_cast<float> (
    std::clamp (get_num (obj, "vibrato_pre_delay_ms", def_p.vibrato_pre_delay_ms), 0.0, 2000.0));
  p.vibrato_rate_delay_ms = static_cast<float> (
    std::clamp (get_num (obj, "vibrato_rate_delay_ms", def_p.vibrato_rate_delay_ms), 0.0, 2000.0));
  return p;
}

void
append_factory_presets (std::vector<VocalTunePreset> & list)
{
  auto add = [&] (const char * name, const VocalTuneNoteParams & p) {
    VocalTunePreset pr{};
    std::snprintf (pr.name, sizeof (pr.name), "%s", name);
    pr.is_factory = true;
    pr.params = p;
    list.push_back (pr);
  };
  add ("Default", vocal_tune_params_default ());
  add ("No correction", vocal_tune_params_no_correction ());
  add ("Smooth", vocal_tune_params_smooth ());
  add ("Robotic", vocal_tune_params_robotic ());
}

} /* anonymous namespace */

extern "C" {

bool
vocal_tune_save_json_file (
  const KatnistaVocalTuneState * self,
  const char *                   filepath)
{
  if (!self || !filepath)
    return false;

  char * dir = g_path_get_dirname (filepath);
  if (dir)
    {
      g_mkdir_with_parents (dir, 0755);
      g_free (dir);
    }

  yyjson_mut_doc * doc = yyjson_mut_doc_new (nullptr);
  yyjson_mut_val * root = yyjson_mut_obj (doc);
  yyjson_mut_doc_set_root (doc, root);

  yyjson_mut_obj_add_int (doc, root, "schema_version", 1);
  yyjson_mut_obj_add_bool (doc, root, "active", self->active.load ());
  yyjson_mut_obj_add_int (doc, root, "mode", static_cast<int> (self->mode));
  yyjson_mut_obj_add_int (doc, root, "engine", static_cast<int> (self->engine));
  yyjson_mut_obj_add_bool (doc, root, "sibilance_protect", self->sibilance_protect);
  yyjson_mut_obj_add_int (doc, root, "note_sensitivity", self->note_sensitivity);
  yyjson_mut_obj_add_int (doc, root, "key_pc", self->key_pc);
  yyjson_mut_obj_add_int (doc, root, "scale", static_cast<int> (self->scale));
  yyjson_mut_obj_add_int (doc, root, "snap", static_cast<int> (self->snap));
  yyjson_mut_obj_add_int (
    doc, root, "auto_anchors", static_cast<int> (self->auto_anchors));
  yyjson_mut_obj_add_real (doc, root, "global_volume_db", self->global_volume_db);

  yyjson_mut_val * def_obj = yyjson_mut_obj (doc);
  add_params_to_obj (doc, def_obj, self->default_params);
  yyjson_mut_obj_add_val (doc, root, "default_params", def_obj);

  yyjson_mut_val * notes_arr = yyjson_mut_arr (doc);
  for (const auto & n : self->notes)
    {
      yyjson_mut_val * no = yyjson_mut_obj (doc);
      yyjson_mut_obj_add_uint (doc, no, "id", n.id);
      yyjson_mut_obj_add_sint (doc, no, "start_frame", n.start_frame);
      yyjson_mut_obj_add_sint (doc, no, "end_frame", n.end_frame);
      yyjson_mut_obj_add_real (doc, no, "avg_orig_midi", n.avg_orig_midi);
      yyjson_mut_obj_add_real (doc, no, "target_midi", n.target_midi);
      yyjson_mut_obj_add_bool (doc, no, "manually_moved", n.manually_moved);
      yyjson_mut_obj_add_bool (doc, no, "erased", n.erased);
      yyjson_mut_val * po = yyjson_mut_obj (doc);
      add_params_to_obj (doc, po, n.params);
      yyjson_mut_obj_add_val (doc, no, "params", po);
      yyjson_mut_arr_append (notes_arr, no);
    }
  yyjson_mut_obj_add_val (doc, root, "notes", notes_arr);

  yyjson_mut_val * anch_arr = yyjson_mut_arr (doc);
  for (const auto & a : self->anchors)
    {
      yyjson_mut_val * ao = yyjson_mut_obj (doc);
      yyjson_mut_obj_add_sint (doc, ao, "source_frame", a.source_frame);
      yyjson_mut_obj_add_sint (doc, ao, "target_frame", a.target_frame);
      yyjson_mut_arr_append (anch_arr, ao);
    }
  yyjson_mut_obj_add_val (doc, root, "anchors", anch_arr);

  yyjson_write_err err{};
  bool ok = yyjson_mut_write_file (
    filepath, doc, YYJSON_WRITE_PRETTY, nullptr, &err);
  yyjson_mut_doc_free (doc);
  return ok;
}

bool
vocal_tune_load_json_file (
  KatnistaVocalTuneState * self,
  const char *             filepath)
{
  if (!self || !filepath)
    return false;

  yyjson_read_err err{};
  yyjson_doc *    doc = yyjson_read_file (filepath, 0, nullptr, &err);
  if (!doc)
    return false;

  yyjson_val * root = yyjson_doc_get_root (doc);
  if (!root || !yyjson_is_obj (root))
    {
      yyjson_doc_free (doc);
      return false;
    }

  {
    std::lock_guard<std::mutex> lk (self->state_mtx);
    self->active.store (get_bool (root, "active", true));
    self->mode = static_cast<VocalTuneMode> (
      std::clamp<int64_t> (get_i64 (root, "mode", 0), 0, 1));
    self->engine = static_cast<VocalTuneEngine> (
      std::clamp<int64_t> (get_i64 (root, "engine", 0), 0, 1));
    self->sibilance_protect = get_bool (root, "sibilance_protect", true);
    self->note_sensitivity = static_cast<int> (
      std::clamp<int64_t> (get_i64 (root, "note_sensitivity", 60), 0, 100));
    self->key_pc = static_cast<int> (
      ((get_i64 (root, "key_pc", 0) % 12) + 12) % 12);
    self->scale = static_cast<VocalTuneScale> (
      std::clamp<int64_t> (get_i64 (root, "scale", 0), 0, VT_SCALE_COUNT - 1));
    self->snap = static_cast<VocalTuneSnap> (
      std::clamp<int64_t> (get_i64 (root, "snap", 0), 0, 2));
    self->auto_anchors = static_cast<VocalTuneAutoAnchors> (
      std::clamp<int64_t> (get_i64 (root, "auto_anchors", 1), 0, 2));
    self->global_volume_db = static_cast<float> (
      std::clamp (get_num (root, "global_volume_db", 0.0), -40.0, 12.0));

    yyjson_val * def_obj = yyjson_obj_get (root, "default_params");
    self->default_params =
      read_params_from_obj (def_obj, vocal_tune_params_default ());

    yyjson_val * notes_arr = yyjson_obj_get (root, "notes");
    if (notes_arr && yyjson_is_arr (notes_arr))
      {
        self->notes.clear ();
        uint32_t max_id = 0;
        size_t   idx, max;
        yyjson_val * item;
        yyjson_arr_foreach (notes_arr, idx, max, item)
          {
            if (!yyjson_is_obj (item))
              continue;
            VocalTuneNote n{};
            n.id = static_cast<uint32_t> (get_i64 (item, "id", static_cast<int64_t> (idx + 1)));
            n.start_frame = get_i64 (item, "start_frame", 0);
            n.end_frame = get_i64 (item, "end_frame", 0);
            n.avg_orig_midi = get_num (item, "avg_orig_midi", 60.0);
            n.target_midi = get_num (item, "target_midi", n.avg_orig_midi);
            n.manually_moved = get_bool (item, "manually_moved", false);
            n.erased = get_bool (item, "erased", false);
            n.selected = false;
            n.params = read_params_from_obj (
              yyjson_obj_get (item, "params"), self->default_params);
            if (n.end_frame > n.start_frame)
              {
                self->notes.push_back (n);
                max_id = std::max (max_id, n.id);
              }
          }
        self->next_note_id = max_id + 1;
      }

    yyjson_val * anch_arr = yyjson_obj_get (root, "anchors");
    if (anch_arr && yyjson_is_arr (anch_arr))
      {
        self->anchors.clear ();
        size_t       idx, max;
        yyjson_val * item;
        yyjson_arr_foreach (anch_arr, idx, max, item)
          {
            if (!yyjson_is_obj (item))
              continue;
            VocalTuneAnchor a{};
            a.source_frame = get_i64 (item, "source_frame", 0);
            a.target_frame = get_i64 (item, "target_frame", a.source_frame);
            if (
              a.source_frame > 0
              && a.source_frame < static_cast<int64_t> (self->num_frames)
              && a.target_frame > 0
              && a.target_frame < static_cast<int64_t> (self->num_frames))
              {
                self->anchors.push_back (a);
              }
          }
        std::sort (
          self->anchors.begin (), self->anchors.end (),
          [] (const VocalTuneAnchor & x, const VocalTuneAnchor & y) {
            return x.source_frame < y.source_frame;
          });
      }
  }

  yyjson_doc_free (doc);
  vocal_tune_recompute_pitch_curve (self);
  return true;
}

char *
vocal_tune_default_presets_path (void)
{
  return g_build_filename (
    g_get_user_data_dir (), "katnista", "vocal_tune_presets.json", nullptr);
}

void
vocal_tune_prefs_load (
  const char *         filepath,
  VocalTuneUserPrefs * out_prefs,
  VocalTunePreset **   out_presets,
  size_t *             out_count)
{
  VocalTuneUserPrefs prefs{};
  prefs.estimate_key_scale = true;
  prefs.start_without_correction = false;
  prefs.start_with_last_preset = false;
  prefs.follow_playhead = true;
  prefs.auto_anchors = VT_AUTO_ANCHORS_SINGLE_NOTE;
  std::snprintf (prefs.last_preset_name, sizeof (prefs.last_preset_name), "Default");

  std::vector<VocalTunePreset> list;
  append_factory_presets (list);

  if (filepath)
    {
      yyjson_read_err err{};
      yyjson_doc *    doc = yyjson_read_file (filepath, 0, nullptr, &err);
      if (doc)
        {
          yyjson_val * root = yyjson_doc_get_root (doc);
          if (root && yyjson_is_obj (root))
            {
              yyjson_val * po = yyjson_obj_get (root, "prefs");
              if (po && yyjson_is_obj (po))
                {
                  prefs.estimate_key_scale =
                    get_bool (po, "estimate_key_scale", true);
                  prefs.start_without_correction =
                    get_bool (po, "start_without_correction", false);
                  prefs.start_with_last_preset =
                    get_bool (po, "start_with_last_preset", false);
                  prefs.follow_playhead =
                    get_bool (po, "follow_playhead", true);
                  prefs.auto_anchors = static_cast<VocalTuneAutoAnchors> (
                    std::clamp<int64_t> (get_i64 (po, "auto_anchors", 1), 0, 2));
                  yyjson_val * lp = yyjson_obj_get (po, "last_preset_name");
                  if (lp && yyjson_is_str (lp))
                    {
                      std::snprintf (
                        prefs.last_preset_name, sizeof (prefs.last_preset_name),
                        "%s", yyjson_get_str (lp));
                    }
                }

              yyjson_val * uarr = yyjson_obj_get (root, "user_presets");
              if (uarr && yyjson_is_arr (uarr))
                {
                  size_t       idx, max;
                  yyjson_val * item;
                  yyjson_arr_foreach (uarr, idx, max, item)
                    {
                      if (!yyjson_is_obj (item))
                        continue;
                      yyjson_val * nm = yyjson_obj_get (item, "name");
                      if (!nm || !yyjson_is_str (nm))
                        continue;
                      VocalTunePreset up{};
                      std::snprintf (
                        up.name, sizeof (up.name), "%s", yyjson_get_str (nm));
                      up.is_factory = false;
                      up.params = read_params_from_obj (
                        yyjson_obj_get (item, "params"),
                        vocal_tune_params_default ());
                      list.push_back (up);
                    }
                }
            }
          yyjson_doc_free (doc);
        }
    }

  if (out_prefs)
    *out_prefs = prefs;

  if (out_presets && out_count)
    {
      *out_count = list.size ();
      auto * arr = new VocalTunePreset[list.size ()];
      for (size_t i = 0; i < list.size (); ++i)
        arr[i] = list[i];
      *out_presets = arr;
    }
}

bool
vocal_tune_prefs_save (
  const char *               filepath,
  const VocalTuneUserPrefs * prefs,
  const VocalTunePreset *    presets,
  size_t                     count)
{
  if (!filepath || !prefs)
    return false;

  char * dir = g_path_get_dirname (filepath);
  if (dir)
    {
      g_mkdir_with_parents (dir, 0755);
      g_free (dir);
    }

  yyjson_mut_doc * doc = yyjson_mut_doc_new (nullptr);
  yyjson_mut_val * root = yyjson_mut_obj (doc);
  yyjson_mut_doc_set_root (doc, root);

  yyjson_mut_val * po = yyjson_mut_obj (doc);
  yyjson_mut_obj_add_bool (doc, po, "estimate_key_scale", prefs->estimate_key_scale);
  yyjson_mut_obj_add_bool (
    doc, po, "start_without_correction", prefs->start_without_correction);
  yyjson_mut_obj_add_bool (
    doc, po, "start_with_last_preset", prefs->start_with_last_preset);
  yyjson_mut_obj_add_bool (doc, po, "follow_playhead", prefs->follow_playhead);
  yyjson_mut_obj_add_int (
    doc, po, "auto_anchors", static_cast<int> (prefs->auto_anchors));
  yyjson_mut_obj_add_str (doc, po, "last_preset_name", prefs->last_preset_name);
  yyjson_mut_obj_add_val (doc, root, "prefs", po);

  yyjson_mut_val * uarr = yyjson_mut_arr (doc);
  for (size_t i = 0; i < count; ++i)
    {
      if (presets[i].is_factory)
        continue;
      yyjson_mut_val * item = yyjson_mut_obj (doc);
      yyjson_mut_obj_add_str (doc, item, "name", presets[i].name);
      yyjson_mut_val * params_obj = yyjson_mut_obj (doc);
      add_params_to_obj (doc, params_obj, presets[i].params);
      yyjson_mut_obj_add_val (doc, item, "params", params_obj);
      yyjson_mut_arr_append (uarr, item);
    }
  yyjson_mut_obj_add_val (doc, root, "user_presets", uarr);

  yyjson_write_err err{};
  bool ok = yyjson_mut_write_file (
    filepath, doc, YYJSON_WRITE_PRETTY, nullptr, &err);
  yyjson_mut_doc_free (doc);
  return ok;
}

void
vocal_tune_presets_free (VocalTunePreset * presets)
{
  delete[] presets;
}

} /* extern "C" */
