/* r3d_work.c -- R3D Work on Several Threads
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include "./r3d_work.h"
#include <stdatomic.h>
#include <stddef.h>

#ifdef _WIN32
#   define NOGDI
#   define NOUSER
#   define WIN32_LEAN_AND_MEAN
#   include <windows.h>
#   undef near
#   undef far
#endif

#ifdef R3D_NO_C11_THREADS
#   include <tinycthread.h>
#else
#   include <threads.h>
#endif

#define WORK_THREADS        16          // at most (with the calling thread)

typedef void (*WorkFn)(void *ctx, int i);

typedef struct {
    WorkFn fn;
    void *ctx;
    int count, chunk;
    atomic_int next;                    // first item of the next chunk to take
} WorkJob;

static int WorkThread(void *arg)
{
    WorkJob *J = arg;
    for (int from; (from = atomic_fetch_add(&J->next, J->chunk)) < J->count; )
        for (int i = from; i < J->count && i < from + J->chunk; i++) J->fn(J->ctx, i);
    return 0;
}

void r3d_work_run(int count, int chunk, WorkFn fn, void *ctx)
{
    WorkJob J = { .fn = fn, .ctx = ctx, .count = count, .chunk = chunk };
    atomic_init(&J.next, 0);
    thrd_t thread[WORK_THREADS - 1];
    int threads = 0;
    while (threads < WORK_THREADS - 1 && count > (threads + 1) * chunk &&
           thrd_create(&thread[threads], WorkThread, &J) == thrd_success) threads++;
    WorkThread(&J);
    for (int t = 0; t < threads; t++) thrd_join(thread[t], NULL);
}
