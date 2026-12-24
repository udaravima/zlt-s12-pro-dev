/* The service's log lines. */
#ifndef HCLOG_H
#define HCLOG_H
#include <syslog.h>	/* the priorities */

/* With HOUSECALL_STDERR set the lines go to standard error, else to syslog. */
void hc_log_open(void);
/* Numbers of 7 or more digits are masked. Never pass a key, a PIN or how many
 * digits one has. */
__attribute__((format(printf, 2, 3)))
void hc_log(int prio, const char *fmt, ...);
#endif
