#ifndef ELMS_DURATION_H
#define ELMS_DURATION_H
/* One to nine digits, then exactly one of s m h d, nothing after. Range 1 s .. 30 d.
   Returns 0 or -1. *seconds is written only on success. */
int elms_parse_duration(const char *s, long long *seconds);
#endif
