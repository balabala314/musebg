#include "audio.h"
#include "log.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <pulse/error.h>
#include <pulse/pulseaudio.h>
#include <pulse/simple.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define HISTORY_SIZE 32768
#define HISTORY_MASK (HISTORY_SIZE - 1)
#define TEST_BANDS 16

struct musebg_audio {
	pthread_mutex_t lock;
	pthread_t thread;
	bool thread_started;
	_Atomic bool terminate;

	int rate;
	char *source;
	bool test;
	bool silent;

	double *history;
	uint64_t written;
	double test_freq[TEST_BANDS];
	double test_period[TEST_BANDS];
	double test_phase[TEST_BANDS];
	double test_amp[TEST_BANDS];
};

static void audio_append(struct musebg_audio *a, const double *samples, int count) {
	if (count <= 0) {
		return;
	}
	pthread_mutex_lock(&a->lock);
	size_t pos = (size_t)(a->written & HISTORY_MASK);
	size_t first = (size_t)count;
	if (pos + first > HISTORY_SIZE) {
		first = HISTORY_SIZE - pos;
	}
	memcpy(a->history + pos, samples, first * sizeof(double));
	if ((size_t)count > first) {
		memcpy(a->history, samples + first,
				((size_t)count - first) * sizeof(double));
	}
	a->written += (uint64_t)count;
	pthread_mutex_unlock(&a->lock);
}

static double test_sample(const struct musebg_audio *a, uint64_t idx) {
	double t = (double)idx / (double)a->rate;
	double sum = 0.0;
	for (int i = 0; i < TEST_BANDS; i++) {
		double wave = 0.5 + 0.5 * sin(2.0 * M_PI * t / a->test_period[i] +
				a->test_phase[i]);
		double env = 0.2 + 0.8 * wave * wave;
		sum += sin(2.0 * M_PI * a->test_freq[i] * t) * env * a->test_amp[i];
	}
	return sum * 3200.0;
}

struct pulse_query {
	pa_mainloop *ml;
	pa_context *ctx;
	char *sink;
	bool done;
};

static void sleep_us(long usec) {
	struct timespec ts = {
		.tv_sec = usec / 1000000,
		.tv_nsec = (usec % 1000000) * 1000,
	};
	nanosleep(&ts, NULL);
}

static void query_server_cb(pa_context *c, const pa_server_info *i, void *userdata) {
	(void)c;
	struct pulse_query *q = userdata;
	if (i && i->default_sink_name && i->default_sink_name[0]) {
		size_t len = strlen(i->default_sink_name) + strlen(".monitor") + 1;
		q->sink = malloc(len);
		if (q->sink) {
			snprintf(q->sink, len, "%s.monitor", i->default_sink_name);
		}
	}
	q->done = true;
	if (q->ml) {
		pa_mainloop_quit(q->ml, 0);
	}
}

static void query_state_cb(pa_context *c, void *userdata) {
	struct pulse_query *q = userdata;
	switch (pa_context_get_state(c)) {
	case PA_CONTEXT_READY: {
		pa_operation *op = pa_context_get_server_info(c, query_server_cb, q);
		if (op) {
			pa_operation_unref(op);
		} else {
			q->done = true;
			pa_mainloop_quit(q->ml, 0);
		}
		break;
	}
	case PA_CONTEXT_FAILED:
	case PA_CONTEXT_TERMINATED:
		q->done = true;
		pa_mainloop_quit(q->ml, 0);
		break;
	default:
		break;
	}
}

static char *pulse_default_monitor(struct musebg_audio *a) {
	struct pulse_query q = {0};
	q.ml = pa_mainloop_new();
	if (!q.ml) {
		return NULL;
	}
	q.ctx = pa_context_new(pa_mainloop_get_api(q.ml), "musebg");
	if (!q.ctx) {
		pa_mainloop_free(q.ml);
		return NULL;
	}
	pa_context_set_state_callback(q.ctx, query_state_cb, &q);
	if (pa_context_connect(q.ctx, NULL, PA_CONTEXT_NOFLAGS, NULL) < 0) {
		pa_context_unref(q.ctx);
		pa_mainloop_free(q.ml);
		return NULL;
	}
	/* Poll with a timeout so a dead server cannot block the audio thread forever. */
	for (int i = 0; i < 300 && !q.done && !atomic_load(&a->terminate); i++) {
		if (pa_mainloop_prepare(q.ml, 10000) < 0) {
			break;
		}
		if (pa_mainloop_poll(q.ml) < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (pa_mainloop_dispatch(q.ml) < 0) {
			break;
		}
	}
	pa_context_set_state_callback(q.ctx, NULL, NULL);
	if (pa_context_get_state(q.ctx) != PA_CONTEXT_UNCONNECTED) {
		pa_context_disconnect(q.ctx);
	}
	pa_context_unref(q.ctx);
	pa_mainloop_free(q.ml);
	return q.sink;
}

static void sleep_interruptible(struct musebg_audio *a, int ms) {
	for (int elapsed = 0; elapsed < ms && !atomic_load(&a->terminate); elapsed += 50) {
		sleep_us(50000);
	}
}

static void *audio_thread(void *data) {
	struct musebg_audio *a = data;
	/* 512 frames (~11.6ms at 44.1kHz) keeps 60fps visualizers fed every frame. */
	const int frames = 512;
	const int channels = 2;
	size_t raw_count = (size_t)frames * channels;
	int16_t *raw = malloc(raw_count * sizeof(int16_t));
	double *mono = malloc((size_t)frames * sizeof(double));
	if (!raw || !mono) {
		free(raw);
		free(mono);
		return NULL;
	}

	int failures = 0;
	while (!atomic_load(&a->terminate)) {
		bool automatic = !a->source || a->source[0] == '\0' ||
			strcmp(a->source, "auto") == 0;
		char *source = automatic ? pulse_default_monitor(a) : strdup(a->source);
		if (atomic_load(&a->terminate)) {
			free(source);
			break;
		}
		if (!source) {
			if (failures == 0) {
				musebg_log(MUSEBG_LOG_ERROR, "could not determine the default "
						"PulseAudio/PipeWire monitor source (will retry)");
			}
			failures++;
			sleep_interruptible(a, 2000);
			continue;
		}

		pa_sample_spec ss = {
			.format = PA_SAMPLE_S16LE,
			.rate = (uint32_t)a->rate,
			.channels = (uint8_t)channels,
		};
		pa_buffer_attr attr = {
			.maxlength = (uint32_t)-1,
			.fragsize = (uint32_t)(raw_count * sizeof(int16_t)),
		};
		int err = 0;
		pa_simple *s = pa_simple_new(NULL, "musebg", PA_STREAM_RECORD, source,
				"audio visualizer", &ss, NULL, &attr, &err);
		if (!s) {
			if (failures == 0) {
				musebg_log(MUSEBG_LOG_ERROR, "failed to connect to audio source "
						"'%s': %s (will retry)", source, pa_strerror(err));
			}
			failures++;
			free(source);
			sleep_interruptible(a, 2000);
			continue;
		}
		musebg_log(MUSEBG_LOG_INFO, "capturing audio from '%s'", source);
		free(source);
		failures = 0;

		while (!atomic_load(&a->terminate)) {
			if (pa_simple_read(s, raw, raw_count * sizeof(int16_t), &err) < 0) {
				musebg_log(MUSEBG_LOG_ERROR, "audio read failed: %s (reconnecting)",
						pa_strerror(err));
				break;
			}
			for (int i = 0; i < frames; i++) {
				mono[i] = 0.5 * ((double)raw[i * 2] + (double)raw[i * 2 + 1]);
			}
			audio_append(a, mono, frames);
		}
		pa_simple_free(s);
		if (!atomic_load(&a->terminate)) {
			sleep_interruptible(a, 500);
		}
	}

	free(raw);
	free(mono);
	return NULL;
}

struct musebg_audio *audio_create(const struct audio_config *cfg) {
	struct musebg_audio *a = calloc(1, sizeof(*a));
	if (!a) {
		return NULL;
	}
	pthread_mutex_init(&a->lock, NULL);
	a->rate = cfg && cfg->rate > 0 ? cfg->rate : 44100;
	a->source = cfg && cfg->source ? strdup(cfg->source) : NULL;
	a->test = a->source && strcmp(a->source, "test") == 0;
	a->silent = a->source && strcmp(a->source, "none") == 0;
	for (int i = 0; i < TEST_BANDS; i++) {
		a->test_freq[i] = 62.5 * pow(2.0, i * 0.5);
		a->test_period[i] = 0.55 + 0.19 * i;
		a->test_phase[i] = i * 0.9;
		a->test_amp[i] = 1.0 / (1.0 + i * 0.12);
	}
	a->history = calloc(HISTORY_SIZE, sizeof(double));
	if (!a->history) {
		free(a->source);
		pthread_mutex_destroy(&a->lock);
		free(a);
		return NULL;
	}

	if (!a->test && !a->silent) {
		if (pthread_create(&a->thread, NULL, audio_thread, a) == 0) {
			a->thread_started = true;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "failed to start audio thread");
		}
	}
	return a;
}

void audio_destroy(struct musebg_audio *audio) {
	if (!audio) {
		return;
	}
	atomic_store(&audio->terminate, true);
	if (audio->thread_started) {
		pthread_join(audio->thread, NULL);
	}
	free(audio->history);
	free(audio->source);
	pthread_mutex_destroy(&audio->lock);
	free(audio);
}

int audio_rate(const struct musebg_audio *audio) {
	return audio && audio->rate > 0 ? audio->rate : 44100;
}

int audio_read(struct musebg_audio *audio, uint64_t *cursor, double *out,
		int max_samples) {
	if (max_samples <= 0) {
		return 0;
	}
	if (!audio || audio->silent) {
		return 0;
	}
	if (audio->test) {
		uint64_t base = *cursor;
		for (int i = 0; i < max_samples; i++) {
			out[i] = test_sample(audio, base + (uint64_t)i);
		}
		*cursor = base + (uint64_t)max_samples;
		return max_samples;
	}

	pthread_mutex_lock(&audio->lock);
	if (*cursor > audio->written) {
		*cursor = audio->written;
	}
	uint64_t avail = audio->written - *cursor;
	/* Drop stale samples when a consumer falls behind to keep latency low. */
	if (avail > (uint64_t)max_samples * 3) {
		*cursor = audio->written - (uint64_t)max_samples;
		avail = (uint64_t)max_samples;
	}
	int n = avail < (uint64_t)max_samples ? (int)avail : max_samples;
	if (n > 0) {
		size_t pos = (size_t)(*cursor & HISTORY_MASK);
		size_t first = (size_t)n;
		if (pos + first > HISTORY_SIZE) {
			first = HISTORY_SIZE - pos;
		}
		memcpy(out, audio->history + pos, first * sizeof(double));
		if ((size_t)n > first) {
			memcpy(out + first, audio->history,
					((size_t)n - first) * sizeof(double));
		}
		*cursor += (uint64_t)n;
	}
	pthread_mutex_unlock(&audio->lock);
	return n;
}
