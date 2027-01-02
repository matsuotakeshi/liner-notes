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

/** @brief Stack size in bytes requested for each queue consumer. */
enum { WORKER_STACK_BYTES = 32 * 1024 * 1024 };

/** @brief Queue-owned synchronization state. Keep its address stable through join. */
typedef struct {
#ifdef _WIN32
    CRITICAL_SECTION mutex;       /**< Protects queue data and stop predicate. */
    CONDITION_VARIABLE condition; /**< Wakes the sole consumer. */
    HANDLE handle;                /**< Valid only after startup and before join. */
#else
    pthread_mutex_t mutex;    /**< Protects queue data and stop predicate. */
    pthread_cond_t condition; /**< Wakes the sole consumer. */
    pthread_t handle;         /**< Valid only after startup and before join. */
#endif
    void (*consume)(void); /**< Borrowed callback invoked once without holding the lock. */
} WorkerThread;

#ifdef _WIN32
/** @brief Initial state for one static worker before the first start. */
#define WORKER_THREAD_INITIALIZER {0}

/** @brief Enter the consumer from the platform thread runtime.
 * @param context Borrowed WorkerThread passed by worker_start, live until join.
 * @return Zero for the Windows thread runtime.
 */
static unsigned __stdcall worker_entry(void *context) {
    WorkerThread *thread = context;
    thread->consume();
    return 0;
}
#else
/** @brief Initial state for one static worker before the first start. */
#define WORKER_THREAD_INITIALIZER                                                                  \
    {.mutex = PTHREAD_MUTEX_INITIALIZER, .condition = PTHREAD_COND_INITIALIZER}

/** @brief Enter the consumer from the platform thread runtime.
 * @param context Borrowed WorkerThread passed by worker_start, live until join.
 * @return NULL for the joining POSIX thread.
 */
static void *worker_entry(void *context) {
    WorkerThread *thread = context;
    thread->consume();
    return NULL;
}
#endif

/** @brief Acquire this queue's lock. Pair with worker_unlock on the same thread.
 * @param thread Live queue whose lock the caller does not hold.
 */
static inline void worker_lock(WorkerThread *thread) {
#ifdef _WIN32
    EnterCriticalSection(&thread->mutex);
#else
    pthread_mutex_lock(&thread->mutex);
#endif
}

/** @brief Release the calling thread's queue lock.
 * @param thread Live queue currently locked by this caller.
 */
static inline void worker_unlock(WorkerThread *thread) {
#ifdef _WIN32
    LeaveCriticalSection(&thread->mutex);
#else
    pthread_mutex_unlock(&thread->mutex);
#endif
}

/** @brief Signal the consumer with its queue locked, after publishing a state change.
 * @param thread Borrowed worker whose queue the producer has locked.
 */
static inline void worker_wake(WorkerThread *thread) {
#ifdef _WIN32
    WakeConditionVariable(&thread->condition);
#else
    pthread_cond_signal(&thread->condition);
#endif
}

/** @brief Sleep with the lock released. Recheck the predicate under the reacquired lock.
 * @param thread Borrowed worker with the queue locked on entry and return.
 */
static inline void worker_wait(WorkerThread *thread) {
#ifdef _WIN32
    SleepConditionVariableCS(&thread->condition, &thread->mutex, INFINITE);
#else
    pthread_cond_wait(&thread->condition, &thread->mutex);
#endif
}

/** @brief Start a non-NULL consumer on a static WORKER_THREAD_INITIALIZER instance.
 * The consumer enters unlocked and may run before this function returns.
 * @param thread Idle queue worker, owned by the caller through join.
 * @param consume Borrowed callback that stays valid until the consumer exits.
 * @return Nonzero if started and requiring one join, zero if no thread was started.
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

/** @brief Signal stop under the queue lock, then join without holding it.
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
