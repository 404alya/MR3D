/* r3d_box_faces.h -- R3D Box Faces
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Which faces of a scene's boxes no one can see because other boxes cover them: what a mesh made of many boxes can
// leave out. `hidden` has a byte per box, bit f for face f in the order of R3D's cube mesh data. Exact: a face stays
// whenever it isn't proven covered. Turned boxes show every face and hide none.
#ifndef R3D_BOX_FACES_H
#define R3D_BOX_FACES_H

#include "./r3d_box_volumes.h"
#include "./r3d_mesh_data.h"

#define R3D_FACE_GRID_MAX   (1 << 22)   // entries (~60 bytes each): with more, nothing is hidden

typedef struct { float mn[3], mx[3]; } R3D_FaceGridBox;
typedef struct { unsigned long long key; int first, count; } R3D_FaceGridSlot;

// The boxes that hide, by cell: one grid serves several searches
typedef struct R3D_FaceGrid {
    R3D_FaceGridBox *bx;                // every box
    int *big, bigCount;                 // those in too many cells
    R3D_FaceGridSlot *slots;            // the occupied cells (a hash); NULL: over R3D_FACE_GRID_MAX entries
    unsigned int slotMask;
    int *ids;                           // the cells' boxes, in ascending order
    R3D_FaceGridBox *gbox;              // ... their bounds
} R3D_FaceGrid;

#ifdef __cplusplus
extern "C" {
#endif

// The grid of the boxes that hide others, without those marked in `skip` (NULL: none). False when out of memory
R3DAPI bool R3D_BuildFaceGrid(const R3D_BoxList *boxes, const unsigned char *skip, R3D_FaceGrid *grid);
R3DAPI void R3D_FreeFaceGrid(R3D_FaceGrid *grid);

// How many entries the grid of all of them would have
R3DAPI long long R3D_CountFaceGridEntries(const R3D_BoxList *boxes);

// Adds the hidden faces of every box to `hidden` (zeroed by the caller). False when out of memory
R3DAPI bool R3D_FindHiddenFaces(const R3D_BoxList *boxes, const R3D_FaceGrid *grid, const R3D_MeshData *cube, unsigned char *hidden);

// Searches only these boxes' faces again (a box's faces depend only on the boxes that touch it)
R3DAPI bool R3D_FindHiddenFacesOf(const R3D_BoxList *boxes, const R3D_FaceGrid *grid, const R3D_MeshData *cube, const int *which,
                                  int count, unsigned char *hidden);

// For levels of detail, where nodes (node: per box, -1: none) change their level one by one and a level draws only the
// boxes with keep >= level:
// - keep[b] = 2 for each box that hides a face of `hidden` in another node than its own
R3DAPI bool R3D_KeepNodeOccluders(const R3D_BoxList *boxes, const R3D_FaceGrid *grid, const R3D_MeshData *cube,
                                  const unsigned char *hidden, const int *node, unsigned char *keep);
// - the faces hidden at a level: by a box of the same node that it draws, or by one that every level draws (keep 2)
R3DAPI bool R3D_FindLevelHiddenFaces(const R3D_BoxList *boxes, const R3D_FaceGrid *grid, const R3D_MeshData *cube, int level,
                                     const unsigned char *keep, const int *node, unsigned char *hidden);
// - boxes smaller than `size` may be parts of something bigger: raises keep to `level` for those that make up a thing
//   at least that large. False when out of memory
R3DAPI bool R3D_KeepBoxClusters(const R3D_BoxList *boxes, unsigned char *keep, int level, float size);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
