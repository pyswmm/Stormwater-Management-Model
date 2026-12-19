/*
 *  timer.h - Provides simple timer with millisec resolution
 *
 *  Created on: October 8, 2020
 *  Updated on:
 *
 *  Author:     Michael E. Tryby
 *              US EPA - ORD/CESER
 */

#include <limits.h>
#include "timer.h"


long current_time_millis(void)
{
#ifdef _WIN32
    // Be advised, this counter has low resolution
    return (long)GetTickCount();

#else
    static long sec = -1;
    struct timeval tv;

    gettimeofday(&tv, (void *)NULL);

    if (sec < 0)
        sec = tv.tv_sec;

    return (tv.tv_sec - sec)*1000 + tv.tv_usec/1000;
#endif
}

char *format_time(char *time, long ms)
{
    size_t n = (size_t)(TIMER_LEN + 1);

    if (time == NULL)
        return NULL;

    if (ms < 1)
        snprintf(time, n, "0.00s");
    else if ( ms < 1000 )
        snprintf(time, n, "< 1.00s");
    else if ( ms < 59995 )
        snprintf(time, n, "%3.2fs", ms * 0.001);
    else {
        // Round to nearest whole second with carry across minutes and hours
        long total_secs = (ms <= LONG_MAX - 500) ? (ms + 500) / 1000 : ms / 1000;
        long hrs = total_secs / 3600;
        unsigned int mins = (unsigned int)((total_secs % 3600) / 60);
        unsigned int secs = (unsigned int)(total_secs % 60);

        if (hrs > 99)
            snprintf(time, n, ">99h");
        else if (hrs > 0)
            snprintf(time, n, "%2u:%02u:%02u", (unsigned int)hrs, mins, secs);
        else
            snprintf(time, n, "%2u:%02u", mins, secs);
    }

    return time;
}
