/* Copyright (C) 2026 Lubos Dolezel */

/*
 * x86Sim (#724): a workloop being serviced queues every event that fires meanwhile for its next servicer, however
 * many there are. The queue was a fixed array of 64 and the rest were dropped: a burst of process exits (jetsam
 * SIGKILLing ~40 idle daemons at once, two EVFILT_PROC knotes on each) lost NOTE_EXITs on launchd_sim's workloop, and
 * the daemons it never reaped stayed zombies it still called running.
 *
 * Compile with the Darling SDK or for the arm64 iOS simulator (xcrun -sdk iphonesimulator clang -target
 * arm64-apple-ios17.0-simulator) and run it in a simulator process, or in any arm64 guest process: kevent_id's
 * workloops are only there for a foreign libSystem. The servicer of one
 * workloop is held while EventCount EVFILT_USER knotes registered on that workloop are triggered, then released; every
 * one of them has to reach a servicer. Exit 0 when all did, 1 otherwise (the count is printed).
 */
#define PRIVATE 1
#include <dlfcn.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/event.h>
#include <unistd.h>

#ifndef EVFILT_WORKLOOP
/* the simulator SDK's sys/event.h has none of the private part (bsd/sys/event.h) */
struct kevent_qos_s {
    uint64_t ident;
    int16_t filter;
    uint16_t flags;
    int32_t qos;
    uint64_t udata;
    uint32_t fflags;
    uint32_t xflags;
    int64_t data;
    uint64_t ext[4];
};
#define EVFILT_WORKLOOP (-17)
#define NOTE_WL_THREAD_REQUEST 0x00000001
#define KEVENT_FLAG_IMMEDIATE 0x000001
#define KEVENT_FLAG_ERROR_EVENTS 0x000002
#define KEVENT_FLAG_WORKLOOP 0x000400
#endif
#ifndef KEVENT_FLAG_WORKQ
#define KEVENT_FLAG_WORKQ 0x000020
#endif

enum { EventCount = 200 };
static const uint64_t loop_id = 0x90002a000;
static atomic_int binds;
static atomic_int delivered;
static atomic_int error_count;
static atomic_bool held;
static atomic_bool release;
static int (*submit)(uint64_t, const struct kevent_qos_s *, int, struct kevent_qos_s *,
                     int, void *, size_t *, unsigned);

static int change(const struct kevent_qos_s *note)
{
    struct kevent_qos_s result;
    int count = submit(loop_id, note, 1, &result, 1, NULL, NULL,
                       KEVENT_FLAG_WORKLOOP | KEVENT_FLAG_IMMEDIATE | KEVENT_FLAG_ERROR_EVENTS);
    return count < 0 ? errno : count ? (int)result.data : 0;
}

static void worker(unsigned long priority)
{
    (void)priority;
}

static void kevent_worker(void **events, int *count)
{
    (void)events;
    *count = 0;
}

static void workloop_worker(uint64_t *id, void **events, int *count)
{
    struct kevent_qos_s *event = *events;
    if (*id != loop_id)
        atomic_fetch_add(&error_count, 1);
    for (int i = 0; i < *count; ++i) {
        if (event[i].filter == EVFILT_USER)
            atomic_fetch_add(&delivered, 1);
        else if (event[i].filter != EVFILT_WORKLOOP)
            atomic_fetch_add(&error_count, 1);
    }
    // the first servicer (the thread request's) is held while the events fire
    if (atomic_fetch_add(&binds, 1) == 0) {
        atomic_store(&held, true);
        while (!atomic_load(&release))
            usleep(1000);
    }
    *count = 0;
}

int main(void)
{
    int (*init)(void (*)(unsigned long), void (*)(void **, int *),
                void (*)(uint64_t *, void **, int *), int, int) =
        dlsym(RTLD_DEFAULT, "_pthread_workqueue_init_with_workloop");
    int (*workq_kevent)(int, const struct kevent_qos_s *, int, struct kevent_qos_s *, int,
                        void *, size_t *, unsigned) = dlsym(RTLD_DEFAULT, "kevent_qos");
    submit = dlsym(RTLD_DEFAULT, "kevent_id");
    if (!init || !submit || !workq_kevent)
        return 2;
    if (init(worker, kevent_worker, workloop_worker, 0, 0))
        return 3;
    // as libdispatch's first kevent (_dispatch_kevent_workqueue_init): sets up the process's workq kqueue
    if (workq_kevent(-1, NULL, 0, NULL, 0, NULL, NULL,
                     KEVENT_FLAG_WORKQ | KEVENT_FLAG_IMMEDIATE | KEVENT_FLAG_ERROR_EVENTS) < 0)
        return 2;

    for (unsigned i = 1; i <= EventCount; ++i) {
        struct kevent_qos_s note = {
            .ident = i, .filter = EVFILT_USER, .flags = EV_ADD | EV_CLEAR, .qos = 0x4ff,
        };
        if (change(&note))
            return 4;
    }

    struct kevent_qos_s request = {
        .ident = loop_id, .filter = EVFILT_WORKLOOP, .flags = EV_ADD | EV_ENABLE,
        .fflags = NOTE_WL_THREAD_REQUEST, .qos = 0x4ff,
    };
    if (change(&request))
        return 5;
    for (int i = 0; i < 250 && !atomic_load(&held); ++i)
        usleep(20000);
    if (!atomic_load(&held))
        return 6;

    for (unsigned i = 1; i <= EventCount; ++i) {
        struct kevent_qos_s note = {
            .ident = i, .filter = EVFILT_USER, .fflags = NOTE_TRIGGER, .qos = 0x4ff,
        };
        if (change(&note))
            return 7;
    }
    // the manager thread queues them on the workloop while its servicer is held
    usleep(500000);
    atomic_store(&release, true);
    for (int i = 0; i < 250 && atomic_load(&delivered) < EventCount; ++i)
        usleep(20000);
    // a few more batches would show up as more than EventCount
    usleep(200000);

    printf("delivered=%d of %d binds=%d errors=%d\n", atomic_load(&delivered), EventCount,
           atomic_load(&binds), atomic_load(&error_count));
    return atomic_load(&delivered) == EventCount && !atomic_load(&error_count) ? 0 : 1;
}
