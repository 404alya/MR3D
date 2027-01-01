/* r3d_scene_draw.h -- R3D Scene Draws
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Draws a large static scene: objects in cells (r3d_cells.h), each cell of a group one draw that is culled on its own,
// left out behind large boxes (r3d_box_occluders.h) and drawn from levels far away (r3d_box_levels.h, r3d_lod.h).
//
// A frame: with a pass of R3D_DRAW_SEEN queue the draws the camera can see, and from R3D_PushLateDraws' callback, which
// runs only when a shadow map is rendered, the same calls with R3D_DRAW_LATE queue the rest. Or all at once: R3D_DRAW_ALL.
#ifndef R3D_SCENE_DRAW_H
#define R3D_SCENE_DRAW_H

#include "./r3d_box_levels.h"
#include "./r3d_box_occluders.h"
#include "./r3d_cells.h"
#include "./r3d_frustum.h"
#include "./r3d_material.h"
#include "./r3d_model.h"

// Which draws are queued: all; those the camera can see; the others (out of its view, behind the large boxes, or shadow
// casters only)
enum { R3D_DRAW_ALL, R3D_DRAW_SEEN, R3D_DRAW_LATE };

typedef struct {
    int part;                       // R3D_DRAW_*
    R3D_Frustum frustum;            // the camera's, for R3D_DRAW_SEEN and R3D_DRAW_LATE
    R3D_BoxOccluders *occluders;    // NULL: none
} R3D_DrawPass;

// One draw: instances [first, first + count) of its group, bounds = the union of theirs. A range of merged boxes is its
// `mesh` instead (empty: none)
typedef struct {
    int group, first, count;
    BoundingBox bounds;
    R3D_Mesh mesh;
    bool shared;                // the caller's: another scene owns the mesh
    bool streamed;              // the mesh is in the scene's levels (R3D_BoxLevels.l0) when resident, not in `mesh`
    int tris;                   // merged boxes: the triangles of the mesh
    float scale, lodDist;       // models: the largest instance scale; the distance their levels are chosen at (with hysteresis)
    int cx, cz;                 // its cell
} R3D_DrawRange;

// How the boxes of a group are drawn
typedef struct {
    R3D_Material material;
    R3D_Mesh cube;                  // the unit cube (its UVs may be the caller's own)
    R3D_InstanceBuffer instances;   // not merged: the group's (R3D_LoadBoxInstances)
    bool merged;                    // the ranges have meshes of their own
    bool noShadow;
    bool moves;                     // vertices can leave the bounds: never left out behind boxes
} R3D_BoxLook;

typedef R3D_BoxLook (*R3D_BoxLookFn)(void *ctx, int group);

typedef struct {
    const R3D_DrawRange *ranges;    // group by group
    int rangeCount;
    const R3D_BoxLevels *levels;    // NULL: none
    R3D_InstanceBuffer unit;        // one instance at the origin, size 1: what a merged mesh is drawn with
    R3D_BoxLookFn look;             // asked once per group and call
    void *ctx;
} R3D_BoxScene;

#define R3D_MESH_LEVEL_MAX  4

// The levels of one mesh as more index lists behind its own (R3D_BuildLodLevels)
typedef struct {
    int levels, at[R3D_MESH_LEVEL_MAX], count[R3D_MESH_LEVEL_MAX];      // at: indices from the mesh's first
    float error[R3D_MESH_LEVEL_MAX];                                    // model units, growing
} R3D_MeshLevels;

// How a group of model instances is drawn
typedef struct {
    R3D_Model model;
    R3D_InstanceBuffer instances;
    bool castShadow, moves;
    const R3D_MeshLevels *levels;   // per mesh, or NULL: always drawn full
    const R3D_Mesh *own;            // the meshes the levels were made for: another vertex range in `model` has none
    R3D_Mesh *scratch;              // room for the model's meshes
} R3D_ModelLook;

#ifdef __cplusplus
extern "C" {
#endif

// Appends the ranges of sorted items (R3D_SortCellItems) of one group: a new one wherever the cell changes. `first` counts
// from items. The array is malloc's. False when out of memory
R3DAPI bool R3D_AddDrawRanges(R3D_DrawRange **ranges, int *count, int *cap, int group, const R3D_CellItem *items, int itemCount);

// The mesh as a draw that only casts the shadows it casts
R3DAPI R3D_Mesh R3D_GetShadowOnlyMesh(R3D_Mesh mesh);

// Whether the camera has it in view; and not behind the large boxes either (R3D_DRAW_ALL: yes). The same answer for
// R3D_DRAW_SEEN and R3D_DRAW_LATE
R3DAPI bool R3D_IsDrawInView(const R3D_DrawPass *pass, BoundingBox bounds);
R3DAPI bool R3D_IsDrawSeen(const R3D_DrawPass *pass, BoundingBox bounds, bool moves);

// Whether this pass leaves a draw out; shadowOnly: one that is for the shadow maps only
R3DAPI bool R3D_IsDrawSkipped(const R3D_DrawPass *pass, BoundingBox bounds, bool moves, bool shadowOnly);

R3DAPI void R3D_DrawBoxRange(const R3D_DrawPass *pass, const R3D_DrawRange *range, const R3D_BoxLook *look, R3D_InstanceBuffer unit,
                             bool shadowOnly);

// The boxes, group by group (draws with equal state keep their order: where boxes of two materials overlap exactly, the
// later one shows, with levels as without). view: R3D_SelectBoxLevels chose levels for it; NULL: everything from level
// 0. shadows: what levels replace is submitted too, to cast only (a late pass, or a frame that renders a shadow map
// without one)
R3DAPI void R3D_DrawBoxScene(const R3D_BoxScene *scene, const R3D_DrawPass *pass, const R3D_LevelView *view, bool shadows);

// Each mesh's coarsest level whose error stays within the view's pixels at this distance for instances of this scale,
// into out. False: all full
R3DAPI bool R3D_PickMeshLevels(const R3D_Mesh *meshes, const R3D_Mesh *own, const R3D_MeshLevels *levels, int count, float scale,
                               const R3D_LevelView *view, float dist, R3D_Mesh *out);

// view: NULL or scale 0: no levels. shadows: as R3D_DrawBoxScene
R3DAPI void R3D_DrawModelRange(const R3D_DrawPass *pass, R3D_DrawRange *range, const R3D_ModelLook *look, const R3D_LevelView *view,
                               bool shadows);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
