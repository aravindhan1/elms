#ifndef ELMS_TIME_H
#define ELMS_TIME_H

#include <time.h>

static inline long long elms_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#endif /* ELMS_TIME_H */
