#ifndef AT_H
#define AT_H

enum at_kind { AT_NONE, AT_DSCI, AT_CLIP, AT_CONN, AT_NOCARRIER, AT_BUSY, AT_NOANSWER, AT_CSSI, AT_CLCC };

struct at_line {
	enum at_kind kind;
	int id, dir, state, cssi;
	char num[24];    /* "" or ^\+?[0-9]{1,20}$ */
	char cause[8];   /* "" or 1..7 digits */
};

/* Parse one unsolicited modem line (no CR/LF). Unknown or malformed lines
 * return AT_NONE. *out is always fully initialised. */
enum at_kind at_parse(const char *line, struct at_line *out);

#endif
