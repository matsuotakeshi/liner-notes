#ifndef LINER_WORKER_THREAD_H
#define LINER_WORKER_THREAD_H

/** @file
 * @brief Private platform support for one queue, its lock and its consumer.
 *
 * Each queue owns a separate static instance. The owner initializes the thread
 * before publishing the queue and stops all producers before joining. Jobs,
 * stop conditions and revocation rules belong to the queue.
 */
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#endif

enum { WORKER_STACK_BYTES = 32 * 1024 * 1024 };

typedef struct {
#ifdef _WIN32
    CRITICAL_SECTION mutex;
    CONDITION_VARIABLE condition;
    HANDLE handle;
#else
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_t handle;
#endif
    void (*consume)(void);
} WorkerThread;

#ifdef _WIN32
#define WORKER_THREAD_INITIALIZER {0}

static unsigned __stdcall worker_entry(void *context) {
    WorkerThread *thread = context;
    thread->consume();
    return 0;
}
#else
#define WORKER_THREAD_INITIALIZER                                                                  \
    {.mutex = PTHREAD_MUTEX_INITIALIZER, .condition = PTHREAD_COND_INITIALIZER}

static void *worker_entry(void *context) {
    WorkerThread *thread = context;
    thread->consume();
    return NULL;
}
#endif

/** Acquire this queue's lock. Pair with worker_unlock on the same thread. */
static inline void worker_lock(WorkerThread *thread) {
#ifdef _WIN32
    EnterCriticalSection(&thread->mutex);
#else
    pthread_mutex_lock(&thread->mutex);
#endif
}

/** Release the calling thread's queue lock. */
static inline void worker_unlock(WorkerThread *thread) {
#ifdef _WIN32
    LeaveCriticalSection(&thread->mutex);
#else
    pthread_mutex_unlock(&thread->mutex);
#endif
}

/** Signal the consumer with its queue locked, after publishing a state change. */
static inline void worker_wake(WorkerThread *thread) {
#ifdef _WIN32
    WakeConditionVariable(&thread->condition);
#else
    pthread_cond_signal(&thread->condition);
#endif
}

/** Sleep with the lock released. Recheck the predicate under the reacquired lock. */
static inline void worker_wait(WorkerThread *thread) {
#ifdef _WIN32
    SleepConditionVariableCS(&thread->condition, &thread->mutex, INFINITE);
#else
    pthread_cond_wait(&thread->condition, &thread->mutex);
#endif
}

/** Start a non-NULL consumer on a static WORKER_THREAD_INITIALIZER instance.
 * The consumer enters unlocked. Join exactly once on success, never on failure.
 */
static inline int worker_start(WorkerThread *thread, void (*consume)(void)) {
    thread->consume = consume;
#ifdef _WIN32
    InitializeCriticalSection(&thread->mutex);
    InitializeConditionVariable(&thread->condition);
    thread->handle =
        (HANDLE)_beginthreadex(NULL, WORKER_STACK_BYTES, worker_entry, thread, 0, NULL);
    if (!thread->handle) {
        DeleteCriticalSection(&thread->mutex);
        return 0;
    }
    return 1;
#else
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        return 0;
    }
    int error = pthread_attr_setstacksize(&attr, WORKER_STACK_BYTES);
    if (!error) {
        error = pthread_create(&thread->handle, &attr, worker_entry, thread);
    }
    /* A started thread still needs joining if attribute disposal fails. */
    pthread_attr_destroy(&attr);
    return error == 0;
#endif
}

/** Signal stop under the queue lock, then join without holding it.
 * Call once after producers stop. The consumer decides which jobs to drain or revoke.
 * @param thread Started worker owned by the calling thread.
 * @param ending Queue-owned flag, read under this lock until the consumer exits.
 */
static inline void worker_stop_and_join(WorkerThread *thread, int *ending) {
    worker_lock(thread);
    *ending = 1;
    worker_wake(thread);
    worker_unlock(thread);

#ifdef _WIN32
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
    DeleteCriticalSection(&thread->mutex);
#else
    pthread_join(thread->handle, NULL);
#endif
}

#endif
