#include "log.h"

#include <stdarg.h>
#include <stdio.h>

static enum musebg_log_level log_level = MUSEBG_LOG_INFO;

void musebg_log_init(enum musebg_log_level level) {
	log_level = level;
}

void musebg_log(enum musebg_log_level level, const char *fmt, ...) {
	if (level > log_level) {
		return;
	}

	const char *prefix = "";
	switch (level) {
	case MUSEBG_LOG_ERROR:
		prefix = "error: ";
		break;
	case MUSEBG_LOG_INFO:
		prefix = "info: ";
		break;
	case MUSEBG_LOG_DEBUG:
		prefix = "debug: ";
		break;
	default:
		break;
	}

	FILE *out = level == MUSEBG_LOG_ERROR ? stderr : stdout;
	fprintf(out, "musebg: %s", prefix);

	va_list ap;
	va_start(ap, fmt);
	vfprintf(out, fmt, ap);
	va_end(ap);

	fputc('\n', out);
	fflush(out);
}
