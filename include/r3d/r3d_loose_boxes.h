/* r3d_loose_boxes.h -- R3D Loose Boxes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Boxes drawn on their own, each with a pose that may change every frame: what moves, or what an editor drags. They are
// instanced cubes, one draw per material. R3D_CutBoxes (r3d_box_cut.h) takes them out of the static draws.
#ifndef R3D_LOOSE_BOXES_H
#define R3D_LOOSE_BOXES_H

#include "./r3d_box_volumes.h"
#include "./r3d_instance.h"
#include "./r3d_mesh_data.h"
#include "./r3d_scene_draw.h"

typedef struct { Vector3 position, size, rotationDeg; } R3D_BoxPose;    // position: the middle

typedef struct {
    int group, first, count;            // its material and slots
    BoundingBox bounds;
    R3D_Mesh turned;                    // meshTurned: its turned boxes as one mesh (empty: none), and their bounds
    BoundingBox turnedBounds;
} R3D_LooseRange;

typedef struct {
    R3D_InstanceBuffer instances;
    int *box, count;                    // box of each slot
    R3D_LooseRange *ranges;
    int rangeCount;
    bool meshTurned;
    R3D_MeshData cube;
} R3D_LooseBoxes;

typedef struct {
    R3D_BoxPose (*pose)(void *ctx, int box);
    const R3D_MeshData *(*cube)(void *ctx, int group, const R3D_MeshData *cube);    // the unit cube of a material (`cube`: R3D's)
    void *ctx;
} R3D_LooseCalls;

#ifdef __cplusplus
extern "C" {
#endif

// Those of which[0 .. count) that have a material: by material, then box. meshTurned: the turned boxes of a merged
// material are drawn as the static draws would, as one mesh per material. Nothing is written yet (R3D_UpdateLooseBoxes).
// False when out of memory (nothing is kept)
R3DAPI bool R3D_LoadLooseBoxes(const R3D_BoxList *boxes, const int *which, int count, bool meshTurned, R3D_LooseBoxes *out);
R3DAPI void R3D_UnloadLooseBoxes(R3D_LooseBoxes *loose);

// Writes every slot from the boxes' poses, and the ranges' bounds from boxes->bounds. hide (per box, NULL: none): those
// aren't drawn
R3DAPI void R3D_UpdateLooseBoxes(R3D_LooseBoxes *loose, const R3D_BoxList *boxes, const R3D_LooseCalls *calls, const unsigned char *hide);

// Draws them on `layer`; of a look only the material, the cube and noShadow count. unit: as R3D_BoxScene.unit
R3DAPI void R3D_DrawLooseBoxes(const R3D_LooseBoxes *loose, R3D_BoxLookFn look, void *ctx, R3D_InstanceBuffer unit, R3D_Layer layer);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
