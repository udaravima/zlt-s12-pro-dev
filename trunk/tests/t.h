/* Tiny test harness: T(name) defines a test, RUN(name) runs it, t_exit() reports. */
#ifndef T_H
#define T_H
#include <stdio.h>
#include <string.h>

static int t_failures;

#define T(name) static void name(void)
#define RUN(name) do { fprintf(stderr, "RUN  %s\n", #name); name(); } while (0)

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
	t_failures++; } } while (0)

#define CHECK_STR(got, want) do { const char *t_g = (got), *t_w = (want); \
	if (!t_g || strcmp(t_g, t_w) != 0) { \
	fprintf(stderr, "%s:%d: CHECK_STR failed: %s = \"%s\", want \"%s\"\n", \
		__FILE__, __LINE__, #got, t_g ? t_g : "(null)", t_w); \
	t_failures++; } } while (0)

static inline int t_exit(void)
{
	if (t_failures)
		fprintf(stderr, "FAILED: %d check(s)\n", t_failures);
	return t_failures ? 1 : 0;
}
#endif
