/* r3d_work.h -- R3D Work on Several Threads
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#ifndef R3D_COMMON_WORK_H
#define R3D_COMMON_WORK_H

// fn(ctx, i) for every i in 0 .. count - 1, in any order; back when all are done. chunk: items taken at a time
void r3d_work_run(int count, int chunk, void (*fn)(void *ctx, int i), void *ctx);

#endif
