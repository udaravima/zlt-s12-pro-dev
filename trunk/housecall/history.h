/* Who did what with the phone menu: one line per event,
 * "time,clock,person,phone,what,result", in a file of mode 0600. */
#ifndef HISTORY_H
#define HISTORY_H

/* time: "YYYY-MM-DD HH:MM:SS", local; clock: "ok" or "unset". */
struct hist_row { char time[20]; char clock[6]; char person[25]; char phone[25]; char what[12]; char result[16]; };

/* 0, or -1: then nothing was added. A field may hold printable ASCII only,
 * without commas and quotes. The folder is never made. */
int history_add(const char *path, const struct hist_row *r);
/* The newest rows first, at most max; how many. 0 also if the file can't be
 * read. Damaged lines are skipped. */
int history_last(const char *path, struct hist_row *out, int max);
#endif
