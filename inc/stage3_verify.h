// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#ifndef __STAGE3_VERIFY_H__
#define __STAGE3_VERIFY_H__

typedef struct ZRegion ZRegion;

int
stage3_verify_run (void);

/**
 * Loads an arbitrary audio file via audio_clip_new_from_file() and runs
 * Katnista Vocal Tune analysis + key/scale estimation, printing exact timing
 * and decoded metrics (CLI helper for --bench-audio-file <path>).
 */
int
stage3_bench_audio_file (const char * filepath);

/**
 * Creates a demo stereo vocal Audio track + region with Katnista Vocal Tune
 * analyzed & rendered for UI screenshot verification.
 */
ZRegion *
stage3_create_demo_vocal_region (void);

ZRegion *
stage34_create_trimmed_vocal_region (void);

#endif /* __STAGE3_VERIFY_H__ */
