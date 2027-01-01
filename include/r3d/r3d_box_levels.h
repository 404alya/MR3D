/* r3d_box_levels.h -- R3D Box Mesh Levels
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Coarser levels for a scene of many boxes that are drawn as merged meshes, one per cell and material.
//
// Far from the camera a small box can't be seen, but it still costs its vertices and, with its neighbours, its cell's
// draw call. Two levels: per 4 x 4 cells (level 1) and 16 x 16 cells (level 2) and material, one mesh of the boxes the
// level keeps, with the hidden faces searched again without the dropped ones. A level drops a box whose second largest
// size is under R3D_BOX_LEVEL_SIZE_1 / _2, unless it touches others under that size and together they reach it. A
// level is drawn from the distance where that size is under R3D_GetLevelView's pixels on screen. Boxes wider than a
// cell are only in level 0. A box that hides a face of a box outside its level 1 node is kept at every level (nodes are
// selected one by one: a neighbour's mesh must not rely on a box this node leaves out). Level 0 is the caller's meshes.
#ifndef R3D_BOX_LEVELS_H
#define R3D_BOX_LEVELS_H

#include "./r3d_box_faces.h"
#include "./r3d_instance.h"
#include "./r3d_mesh.h"

#define R3D_BOX_LEVEL_SIZE_1        0.18f
#define R3D_BOX_LEVEL_SIZE_2        0.70f
#define R3D_BOX_LEVEL_HYSTERESIS    0.9f    // a node drawn coarse stays so down to this x its distance

// A draw of level 0: boxes order[first .. first + count) of one material (group), all in one cell
typedef struct { int group, first, count; } R3D_BoxRange;

typedef struct {
    R3D_BoxList boxes;              // with its materials; those that are `moving` are in no level
    const int *order;               // the boxes in draw order, material by material
    int orderCount;
    const R3D_BoxRange *ranges;
    int rangeCount;
    float cellSize;                 // the cells the ranges were made with (R3D_MakeCellItem)
    const unsigned char *hidden;    // level 0's hidden faces (R3D_FindHiddenFaces)
    const R3D_FaceGrid *grid;       // the grid they were searched with, or NULL: built again
    const int *keys;                // NULL, or per box a value its instances carry (custom.x; custom.y = 1)
    const bool *keyed;              // ... for the boxes of these materials (boxes.flagStride apart)
} R3D_BoxLevelSource;

// Level 0 is the box
// ranges; a level 1 node is 4 x 4 of their 32 m cells (128 m), a level 2 node 4 x 4 level 1 nodes
// (512 m). Per node and material a level mesh leaves small boxes out; its visible faces are
// instances of one face of the unit cube.
typedef struct {
    int level;                  // 1 or 2
    BoundingBox bounds;         // of its boxes (the ones a level leaves out too): the selection distance
    int parent;                 // level 1: its level 2 node; level 2: -1
    int meshFirst, meshCount;   // its level meshes, one per material
    bool far, shown;            // selection: far enough for its level (hysteresis) / drawn this frame
    bool ready;                 // level 1: all of its level 0 can be drawn (streaming)
    bool farKept;               // `far` of the camera's frames while a probe's picture is taken
} R3D_BoxLevelNode;

typedef struct {
    int group, node;            // material and node
    int first, count;           // the boxes it keeps: R3D_BoxLevels.boxes[first .. first + count)
    BoundingBox bounds;         // of those
    int at[7], n[7];            // its instances in the level's buffers by cube face (0..5: `faces`,
                                // one per visible face; 6: `turned`, one per turned box)
} R3D_BoxLevelMesh;

typedef struct R3D_BoxLevels {
    R3D_BoxLevelNode *nodes;             // the level 2 nodes, then the level 1 nodes (grouped by their parent)
    int nodeCount, nodeCap;
    R3D_BoxLevelMesh *meshes;
    int meshCount, meshCap;
    int *boxes;
    int boxTotal, boxCap;
    unsigned char *keep;        // per box: the coarsest level that keeps it
    unsigned char *hidden[3];   // per box its hidden faces at each level
    int *rangeNode;             // per box range: its level 1 node (-1: in no level)
    int rangeCount;
    int *order;                 // the meshes by material, level and node: their instances' order
    R3D_InstanceBuffer faces[2];    // level 1 / 2: position, scale (keyed: custom) of each face's box
    R3D_InstanceBuffer turned[2];   // ... and of each turned box, with its rotation
    int faceDir[6];             // the unit cube's face f: which way it looks (+x -x +y -y +z -z)
    int dropped[2];             // boxes level 1 / 2 leave out
    int refs;                   // how many scenes share these
    double mb[2];               // video memory of level 1 / 2
    // Level 0 streamed: per box range its mesh when resident, per level 1
    // node its ranges (nodeRanges[nodeStart[n] .. nodeStart[n + 1])), per range where its boxes are in
    // drawOrder (the boxes in draw order)
    R3D_Mesh *l0;
    unsigned char *taken;       // l0[r] has its owner (the caller's)
    int *nodeStart, *nodeRanges, *l0At, *drawOrder;
    R3D_MeshData cube;          // the unit cube the meshes are built from
} R3D_BoxLevels;

// Where levels are seen from: `scale` is pixels per metre of size at 1 m (orthographic: at any distance) over the
// pixels a level may be wrong by; 0: no levels
typedef struct { Vector3 eye; float scale; bool ortho; } R3D_LevelView;

// Level meshes' faces that follow each other in a level's buffer, drawn as one
typedef struct {
    int level, face, group, at, count;      // face 6: turned boxes (whole cubes)
    BoundingBox bounds;
} R3D_BoxLevelRun;

typedef void (*R3D_BoxLevelRunFn)(void *ctx, const R3D_BoxLevelRun *run);

#ifdef __cplusplus
extern "C" {
#endif

// Builds them (the GL thread). NULL when out of memory: everything stays level 0
R3DAPI R3D_BoxLevels *R3D_LoadBoxLevels(const R3D_BoxLevelSource *source);

// Drops one reference (refs); the last frees them
R3DAPI void R3D_UnloadBoxLevels(R3D_BoxLevels *levels);

R3DAPI R3D_LevelView R3D_GetLevelView(Camera3D camera, int renderHeight, float pixels);

// The distance a level is chosen at for something with these bounds
R3DAPI float R3D_GetLevelDistance(const R3D_LevelView *view, BoundingBox bounds);

// Chooses the nodes drawn from their levels. False: everything is level 0. streamed: a level 1 node that isn't `ready`
// is drawn from its level
R3DAPI bool R3D_SelectBoxLevels(R3D_BoxLevels *levels, const R3D_LevelView *view, bool streamed);

// Whether a chosen level draws this range's boxes
R3DAPI bool R3D_IsRangeInLevel(const R3D_BoxLevels *levels, int range);

// What the chosen nodes draw of the level meshes order[from .. to): each run of instances to fn, per level, face and
// material. cast: instead, what casts shadows for level 0 that isn't resident
R3DAPI void R3D_ForBoxLevelRuns(const R3D_BoxLevels *levels, const R3D_LevelView *view, int from, int to, bool cast,
                                R3D_BoxLevelRunFn fn, void *ctx);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
