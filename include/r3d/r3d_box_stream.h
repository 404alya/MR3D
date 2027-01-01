/* r3d_box_stream.h -- R3D Box Mesh Streaming
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Keeps only the near meshes of a scene with levels (r3d_box_levels.h) in memory. Per level 1 node the meshes of level 0
// are built from the boxes, within about a millisecond a frame, nearest first; until all of a node's are there its
// level 1 (always resident) is drawn, and casts for it: never a hole. They are built a little before the distance where
// level 1 takes over, and released a little beyond it, or the farthest first over a budget.
#ifndef R3D_BOX_STREAM_H
#define R3D_BOX_STREAM_H

#include "./r3d_box_levels.h"
#include "./r3d_scene_draw.h"

typedef struct {
    R3D_LevelView view;
    Vector3 forward;
    bool on;                        // false: everything, now
    bool settle;                    // all that is wanted, now
    bool keep;                      // release nothing (a picture from another place than the camera's)
    float range;                    // level 0 at least this far (what sun shadows are cast from)
    float now;                      // what is nearer is built now, whatever it takes
    double budget;                  // bytes; 0: no limit
} R3D_BoxStreamView;

typedef struct {
    bool (*build)(void *ctx, int range, R3D_Mesh *out);     // a range's mesh (R3D_MakeBoxMeshData). False when out of memory
    void (*release)(void *ctx, R3D_Mesh *mesh);             // takes the mesh over: a draw of it may be pending
    void (*ready)(void *ctx, BoundingBox bounds);           // a node's level 0 is there
    void *ctx;
} R3D_BoxStreamCalls;

typedef struct {
    int built, released, pending;   // meshes; pending: wanted and not built yet
    bool overBudget;                // level 1 is drawn closer than its distance
    bool failed;                    // a mesh could not be built
    double ms;
} R3D_BoxStreamResult;

#ifdef __cplusplus
extern "C" {
#endif

// The bytes of a mesh in video memory
R3DAPI double R3D_GetMeshBytes(const R3D_Mesh *mesh);

// Sets the nodes' `ready` from what is there
R3DAPI void R3D_MarkBoxStream(R3D_BoxLevels *levels, const R3D_DrawRange *ranges);

// A frame's builds and releases, in levels->l0 of the ranges that are `streamed`. After R3D_MarkBoxStream
R3DAPI R3D_BoxStreamResult R3D_UpdateBoxStream(R3D_BoxLevels *levels, const R3D_DrawRange *ranges, const R3D_BoxStreamView *view,
                                               const R3D_BoxStreamCalls *calls);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
