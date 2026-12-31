#ifndef MUSEBG_AUDIO_H
#define MUSEBG_AUDIO_H

#include <stdint.h>

#include "config.h"

struct musebg_audio;

struct musebg_audio *audio_create(const struct audio_config *cfg);
void audio_destroy(struct musebg_audio *audio);
int audio_rate(const struct musebg_audio *audio);

/*
 * Read up to max_samples newly captured mono samples for the given consumer
 * cursor and return the number of samples written to out (0 when no new audio
 * is available).
 */
int audio_read(struct musebg_audio *audio, uint64_t *cursor, double *out,
		int max_samples);

/*
 * Read up to max_frames newly captured stereo frames into out as interleaved
 * L, R sample pairs and return the number of frames written.
 */
int audio_read_stereo(struct musebg_audio *audio, uint64_t *cursor, double *out,
		int max_frames);

#endif
