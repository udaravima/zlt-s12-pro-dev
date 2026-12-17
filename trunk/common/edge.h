/* Edge protocol between mobiled and trunkd: one line per message, space-separated. */
#ifndef EDGE_H
#define EDGE_H
#include <stddef.h>

enum wan_state { WAN_FIBRE, WAN_LTE, WAN_NONE };

enum edge_kind { E_UNKNOWN, E_HELLO, E_STATE, E_WAN, E_RING, E_ALERTING, E_ACTIVE,
		 E_END, E_WAITING, E_ERR, E_ANSWER, E_DIAL, E_HANGUP, E_REJECTWAIT,
		 E_DTMF, E_REFUSED, E_INDTMF };

/* Positional arguments in table order: RING a, DIAL a b, REFUSED a b c, HANGUP [a],
 * END a, ERR a, ANSWER a (extension). Unused fields are "". */
struct edge_msg { enum edge_kind kind; char a[33]; char b[33]; char c[16]; };

/* Returns the kind, or E_UNKNOWN (m->kind set likewise) if the line or any field is invalid. */
enum edge_kind edge_parse(const char *line, struct edge_msg *m);
/* Writes "<line>\n" into buf. Returns its length, or -1 if invalid or it does not fit. */
int edge_format(const struct edge_msg *m, char *buf, size_t n);
const char *wan_name(enum wan_state w);
#endif
