/* Force-included when building the preview with MSVC: POSIX/BSD bits newlib has. */
#pragma once
#ifdef _MSC_VER
#include <string.h>
#include <time.h>

static __inline size_t strlcpy(char *dst, const char *src, size_t size)
{
    size_t len = strlen(src);
    if (size) {
        size_t n = len >= size ? size - 1 : len;
        memcpy(dst, src, n);
        dst[n] = '\0';
    }
    return len;
}

#define gmtime_r(t, tm) (gmtime_s((tm), (t)) == 0 ? (tm) : NULL)
#endif
