#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef __i386__
#error Expected a native x86 32-bit compiler target
#endif

_Static_assert(sizeof(void *) == 4, "unexpected pointer width");
_Static_assert(sizeof(off_t) >= 8, "large-file ABI required");
#ifdef __FreeBSD__
_Static_assert(sizeof(time_t) == sizeof(int32_t) && (time_t)-1 < 0,
               "FreeBSD i386 requires signed 32-bit time_t");
#else
_Static_assert(sizeof(time_t) >= 8, "time64 ABI required");
#endif

int main(void) {
#ifdef __FreeBSD__
    /* The last representable second in the native FreeBSD i386 time ABI. */
    const time_t stamp = INT32_MAX;
    const struct tm expected = {
        .tm_year = 138,
        .tm_mon = 0,
        .tm_mday = 19,
        .tm_hour = 3,
        .tm_min = 14,
        .tm_sec = 7,
    };
    const char *timestamp = "2038-01-19 03:14:07 (signed 32-bit time_t limit)";
#else
    const time_t stamp = INT64_C(2208988800);
    const struct tm expected = {.tm_year = 140, .tm_mon = 0, .tm_mday = 1};
    const char *timestamp = "2040-01-01 00:00:00";
#endif
    struct tm calendar;
    if (!gmtime_r(&stamp, &calendar) || calendar.tm_year != expected.tm_year ||
        calendar.tm_mon != expected.tm_mon || calendar.tm_mday != expected.tm_mday ||
        calendar.tm_hour != expected.tm_hour || calendar.tm_min != expected.tm_min ||
        calendar.tm_sec != expected.tm_sec) {
        return 1;
    }

    /* Sparse temporary file, with a byte written beyond signed 32-bit off_t. */
    const off_t offset = INT64_C(2147483648) + 37;
    FILE *file = tmpfile();
    if (!file) {
        return 1;
    }
    int fd = fileno(file);
    struct stat record;
    int failed =
        pwrite(fd, "X", 1, offset) != 1 || fstat(fd, &record) || record.st_size != offset + 1;
    char value = 0;
    if (!failed) {
        failed = pread(fd, &value, 1, offset) != 1 || value != 'X';
    }
    if (fclose(file) || failed) {
        return 1;
    }
    printf("PASS: ELF32 x86, UTC %s, and sparse file offsets beyond 2 GiB\n", timestamp);
    return 0;
}
