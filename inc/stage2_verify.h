// SPDX-FileCopyrightText: © 2026 LibreLass
// SPDX-License-Identifier: AGPL-3.0-or-later

#ifndef __STAGE2_VERIFY_H__
#define __STAGE2_VERIFY_H__

/**
 * Runs headless Stage 2 real-plugin, project lifecycle, export, and RT safety
 * verification tests. Returns 0 on success, non-zero on any failure.
 */
int
stage2_verify_run (void);

#endif
