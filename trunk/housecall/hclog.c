/* See hclog.h. */
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include "hclog.h"
#include "mask.h"

static bool to_stderr;

void hc_log_open(void)
{
	to_stderr = getenv("HOUSECALL_STDERR") != NULL;
	openlog("housecall", LOG_PID, LOG_DAEMON);
}

void hc_log(int prio, const char *fmt, ...)
{
	char raw[512], msg[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(raw, sizeof raw, fmt, ap);
	va_end(ap);
	mask_digits(raw, msg, sizeof msg);
	mask_keys(msg);
	if (to_stderr)
		fprintf(stderr, "housecall: %s\n", msg);
	else
		syslog(prio, "%s", msg);
}
