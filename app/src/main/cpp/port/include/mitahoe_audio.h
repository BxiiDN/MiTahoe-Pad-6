/*
 * MiTahoe: AAudio backend status and probes (port/src/audio_aaudio.c).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_AUDIO_H
#define MITAHOE_AUDIO_H
#include <stddef.h>
#include <stdio.h>
#include <time.h>

/* JSON: whether the speaker/microphone streams are open, frames moved, reopenings, the last AAudio error. */
int mitahoe_audio_describe(char *out, size_t len);
/* Diagnostics without a guest: play a quiet 440 Hz tone (input 0) or capture (input 1) for `ms`. JSON result. */
int mitahoe_audio_probe(int input, int ms, char *out, size_t len);

#endif
