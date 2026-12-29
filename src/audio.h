#ifndef MUSEBG_AUDIO_H
#define MUSEBG_AUDIO_H

#include <stdint.h>

#include "config.h"

struct musebg_audio;

struct musebg_audio *audio_create(const struct audio_config *cfg);
void audio_destroy(struct musebg_audio *audio);
int audio_rate(const struct musebg_audio *audio);

/*
 * Read up to max_samples mono samples for the given consumer cursor.
 * The output is always filled with max_samples values: when no new audio is
 * available the missing samples are zero-padded, which lets visualizers decay.
 */
void audio_read(struct musebg_audio *audio, uint64_t *cursor, double *out,
		int max_samples);

#endif
