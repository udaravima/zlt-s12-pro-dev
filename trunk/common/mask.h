/* Syslog number masking (R15), shared by mobiled and trunkd. */
#ifndef MASK_H
#define MASK_H
#include <stddef.h>

/* R15: copy in to out (size n, always terminated) with every run of 7 or
 * more digits masked to its last 3 ("0700000001" -> "*******001"). Shorter
 * runs stay as they are. */
void mask_digits(const char *in, char *out, size_t n);
#endif
