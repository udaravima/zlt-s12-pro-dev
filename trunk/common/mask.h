/* Masking of numbers (R15) and pressed keys in the log, shared by mobiled and trunkd. */
#ifndef MASK_H
#define MASK_H
#include <stddef.h>

/* R15: copy in to out (size n, always terminated) with every run of 7 or
 * more digits masked to its last 3 ("0700000001" -> "*******001"). Shorter
 * runs stay as they are. */
void mask_digits(const char *in, char *out, size_t n);

/* Pressed keys can be a PIN: replaces each one by "?" in s, in place. Knows how
 * the edge ("INDTMF 5", "DTMF 5"), the modem ("AT+VTS=5") and ARI ("dtmf=5",
 * "digit":"5") write them. */
void mask_keys(char *s);
#endif
