/* The service: answers the calls that Asterisk hands over at 880. */
#ifndef SERVE_H
#define SERVE_H

/* Until SIGTERM or SIGINT. The exit code. */
int serve_main(void);
#endif
