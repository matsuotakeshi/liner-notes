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
_Static_assert(sizeof(time_t) >= 8, "time64 ABI required");

int main(void) {
    /* 2040-01-01 00:00:00 UTC. No system-clock change is necessary. */
    const time_t stamp = INT64_C(2208988800);
    struct tm calendar;
    if (!gmtime_r(&stamp, &calendar) || calendar.tm_year != 140 ||
        calendar.tm_mon != 0 || calendar.tm_mday != 1) return 1;

    /* Sparse temporary file, with a byte written beyond signed 32-bit off_t. */
    const off_t offset = INT64_C(2147483648) + 37;
    FILE *file = tmpfile();
    if (!file) return 1;
    int fd = fileno(file);
    struct stat record;
    int failed = pwrite(fd, "X", 1, offset) != 1 || fstat(fd, &record) ||
                 record.st_size != offset + 1;
    char value = 0;
    if (!failed) failed = pread(fd, &value, 1, offset) != 1 || value != 'X';
    if (fclose(file) || failed) return 1;
    puts("PASS: ELF32 x86, 2040 UTC, and sparse file offsets beyond 2 GiB");
    return 0;
}
