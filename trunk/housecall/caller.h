/* Who is calling: the kind of channel and the number, packed into the 16-byte
 * AudioSocket ID that Asterisk hands to housecall. */
#ifndef CALLER_H
#define CALLER_H
#include <stdint.h>

/* the ID is 32 hex digits: the kind, padding 'f', then the number */
enum caller_kind { CALLER_SIM = 'a', CALLER_INSIDE = 'b' };
struct caller { enum caller_kind kind; char num[25]; };              /* digits only, 2 to 24 */

/* The ID as UUID text. 0, or -1 if the kind or the number doesn't fit. */
int caller_to_uuid(const struct caller *c, char out[37]);
/* 0, or -1 if this isn't an ID of ours; *c is then empty. */
int caller_from_uuid(const uint8_t raw[16], struct caller *c);
#endif
