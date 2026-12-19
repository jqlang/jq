#ifndef JQ_ISO8601_H
#define JQ_ISO8601_H

#include <stddef.h>
#include <time.h>

/*
 * Parses [buf, buf + len) as an ISO 8601 date and time of day.
 *
 * On success stores the number of seconds since the Unix epoch in *out and
 * returns 1.  On failure returns 0 and leaves *out untouched.
 */
int iso8601_parse(const char *buf, size_t len, double *out);

/* Returns the first unconsumed character and the offset east of UTC in seconds,
 * or NULL for an invalid offset. An absent offset consumes nothing. */
const char *iso8601_parse_offset(const char *buf, const char *end, int *offset);
/* Adjust a broken-down date by an ISO 8601 offset without a time_t round trip. */
void iso8601_to_utc(struct tm *tm, int offset);

#endif /* JQ_ISO8601_H */
