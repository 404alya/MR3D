/* r3d_box_cut.h -- R3D Box Cut
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Takes boxes out of a scene's static draws (r3d_scene_draw.h), so they can be drawn on their own (r3d_loose_boxes.h),
// and puts them back.
#ifndef R3D_BOX_CUT_H
#define R3D_BOX_CUT_H

#include "./r3d_box_faces.h"
#include "./r3d_scene_draw.h"

// The static draws; the arrays stay the caller's
typedef struct {
    R3D_BoxList boxes;
    R3D_DrawRange *ranges;
    const int *rangeOf;                 // per box its range, -1: none
    const int *order;                   // the boxes in the order of the ranges, group by group
    const int *counts;                  // per group how many of them
    R3D_InstanceBuffer *instances;      // per group that isn't merged
    unsigned char *hidden;              // r3d_box_faces.h, or NULL
} R3D_BoxDraws;

typedef struct {
    // Builds the mesh of range->count boxes (range->mesh is empty). False when out of memory
    bool (*mesh)(void *ctx, R3D_DrawRange *range, const R3D_CellItem *items, const R3D_MeshData *cube);
    void (*unload)(void *ctx, R3D_Mesh mesh);       // one that R3D_KeepBoxCut replaced
    void *ctx;
} R3D_BoxCutCalls;

// What a cut changed
typedef struct {
    unsigned char *hidden;              // the hidden faces before (NULL: not touched)
    int *ranges, rangeCount;            // merged ranges built again without the boxes
    R3D_Mesh *meshes;                   //   their meshes before
    bool *shared;                       //   and whether those were another scene's (R3D_DrawRange.shared)
    int *group, *slot, slotCount;       // boxes of groups that aren't merged: their slots
    Vector3 *scale;                     //   and scales before
} R3D_BoxCut;

#ifdef __cplusplus
extern "C" {
#endif

// Takes which[0 .. count) out: an instanced one gets a zero scale; the merged boxes that touch one of them get their
// hidden faces searched again, and the ranges of the boxes and of those whose faces changed are built again. skip: per
// box, those out of the static draws (these included): they hide nothing and are in no mesh. False when out of memory;
// *cut holds what was changed either way (undo or keep it)
R3DAPI bool R3D_CutBoxes(const R3D_BoxDraws *draws, const int *which, int count, const unsigned char *skip,
                         const R3D_BoxCutCalls *calls, R3D_BoxCut *cut);

// The draws as they were. The cut's own memory stays (R3D_FreeBoxCut)
R3DAPI void R3D_UndoBoxCut(const R3D_BoxDraws *draws, const R3D_BoxCut *cut);

// The change stays: what it replaced is unloaded (not a shared mesh), and the cut freed. Between frames
R3DAPI void R3D_KeepBoxCut(const R3D_BoxDraws *draws, const R3D_BoxCutCalls *calls, R3D_BoxCut *cut);

R3DAPI void R3D_FreeBoxCut(R3D_BoxCut *cut);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
