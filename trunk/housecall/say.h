/* The facts as a list of voice clips, named as in voice/clips.txt. */
#ifndef SAY_H
#define SAY_H
#include <stdint.h>
#include "facts.h"

#define SAY_MAX 48
struct say { const char *clip[SAY_MAX]; int n; };

/* A clip that doesn't fit is dropped. clip must stay valid as long as s. */
void say_add(struct say *s, const char *clip);
/* A length of time, always rounded down. Nothing for a negative one. */
void say_length(struct say *s, int64_t seconds);
/* Appends the sentences about the house; s may hold clips already. */
void say_status(struct say *s, const struct facts *f);
#endif
