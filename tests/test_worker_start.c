/* Inject start failures without creating a consumer. The lifecycle test
 * exercises real threads and successful joins on each platform. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void unexpected_consumer(void) {
    abort();
}

#ifdef _WIN32
#include <windows.h>
#include <process.h>

static unsigned attempts, cleanups;

static uintptr_t fail_create(unsigned stack, unsigned(__stdcall *entry)(void *), void *context) {
    assert(stack == 32u * 1024 * 1024 && entry && context);
    attempts++;
    return 0;
}

static void release_lock(CRITICAL_SECTION *mutex) {
    cleanups++;
    DeleteCriticalSection(mutex);
}

#undef _beginthreadex
#define _beginthreadex(a, stack, entry, context, flags, id) fail_create(stack, entry, context)
#undef DeleteCriticalSection
#define DeleteCriticalSection release_lock
#else
#include <pthread.h>
#include <string.h>

static char events[8], failure;
static unsigned used;

static int record(char event) {
    assert(used + 1 < sizeof(events));
    events[used++] = event;
    events[used] = 0;
    return failure == event;
}

static int set_stack(pthread_attr_t *attr, size_t stack) {
    assert(attr && stack == 32u * 1024 * 1024);
    return record('S');
}

static int create_consumer(pthread_t *handle, const pthread_attr_t *attr, void *(*entry)(void *),
                           void *context) {
    assert(handle && attr && entry && context);
    return record('C');
}

#undef pthread_attr_init
#define pthread_attr_init(attr) record('I')
#undef pthread_attr_setstacksize
#define pthread_attr_setstacksize set_stack
#undef pthread_create
#define pthread_create create_consumer
#undef pthread_attr_destroy
#define pthread_attr_destroy(attr) record('D')
#endif

#include "worker_thread.h"

#ifndef _WIN32
static void check_start(char fail_at, const char *expected, int started) {
    WorkerThread worker = WORKER_THREAD_INITIALIZER;
    failure = fail_at;
    used = 0;
    assert(worker_start(&worker, unexpected_consumer) == started);
    assert(!strcmp(events, expected));
}
#endif

int main(void) {
#ifdef _WIN32
    WorkerThread worker = WORKER_THREAD_INITIALIZER;
    assert(!worker_start(&worker, unexpected_consumer));
    assert(attempts == 1 && cleanups == 1 && !worker.handle);
#else
    check_start('I', "I", 0);
    check_start('S', "ISD", 0);
    check_start('C', "ISCD", 0);
    check_start('D', "ISCD", 1);
    check_start(0, "ISCD", 1);
#endif
    puts("PASS: consumer start failure and cleanup ownership");
    return 0;
}
