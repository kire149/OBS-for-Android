/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdbool.h>

#include <obs-module.h>

/*
 * Penerima PCM dari AudioPlaybackCapture (suara sistem Android).
 *
 * Ada dua jenis penerima:
 *  - screen   : source "Screen Capture" (android_screen_capture), audio ikut layar.
 *  - dedicated: source "Audio Output Capture" (android_audio_output), khusus suara sistem.
 *
 * Kalau ada penerima dedicated, suara hanya dikirim ke sana. Dengan begitu suara
 * tidak terdengar dua kali ketika Desktop Audio dan Screen Capture aktif bersamaan.
 */
bool screen_audio_acquire(obs_source_t *source);
bool screen_audio_acquire_dedicated(obs_source_t *source);
void screen_audio_release(obs_source_t *source);

/*
 * Penghitung pemakai token MediaProjection. Token dilepas ke sistem setelah
 * pemakai terakhir (Screen Capture maupun Audio Output Capture) dihancurkan.
 */
void screen_projection_ref(void);
void screen_projection_unref(void);
