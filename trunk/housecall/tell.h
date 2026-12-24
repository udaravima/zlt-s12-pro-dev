/* Telling people what happened: rows for the history, mails, texts. */
#ifndef TELL_H
#define TELL_H
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include "admin.h"

/* p must stay valid. */
void tell_open(const struct hc_paths *p);
/* A row for now. It is kept until tell_rows(): the file may be on a slow USB
 * stick, so sound that is due goes first. person is empty if nobody is known. */
void tell_row(const char *person, const char *phone, const char *what, const char *result);
void tell_rows(void);
/* " at <local time>", for the middle of a sentence; empty while the clock isn't
 * set. format is strftime()'s. */
void tell_at(char *out, size_t cap, const char *format);
/* house-notify, in the background: a mail once there is internet, or a text to
 * the alert phones only if the house is offline. */
void tell_mail(const char *key, const char *subject, const char *body);
void tell_text(const char *message);
/* A child process has ended. Does nothing unless it was one of these. */
void tell_ended(pid_t pid, int status);
#endif
