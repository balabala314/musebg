#ifndef MUSEBG_LOG_H
#define MUSEBG_LOG_H

enum musebg_log_level {
	MUSEBG_LOG_SILENT = 0,
	MUSEBG_LOG_ERROR = 1,
	MUSEBG_LOG_INFO = 2,
	MUSEBG_LOG_DEBUG = 3,
};

void musebg_log_init(enum musebg_log_level level);
void musebg_log(enum musebg_log_level level, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

#endif
