/* r3d_box_mesh.h -- R3D Box Meshes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// What a scene's boxes are drawn with: one mesh of the visible faces of many boxes, or an instance buffer of unit cubes.
// Both put every corner at the same floats, so a box looks the same either way.
#ifndef R3D_BOX_MESH_H
#define R3D_BOX_MESH_H

#include "./r3d_box_volumes.h"
#include "./r3d_cells.h"
#include "./r3d_instance.h"
#include "./r3d_mesh_data.h"

// Writes a box's key into one of its vertices. face: +x -x +y -y +z -z; corner: on the unit cube (-0.5 .. 0.5)
typedef void (*R3D_BoxVertexFn)(R3D_Vertex *vertex, int key, int face, Vector3 corner);

#ifdef __cplusplus
extern "C" {
#endif

// One mesh of the faces of the boxes items[0 .. count) that aren't in `hidden` (r3d_box_faces.h), from the unit cube
// (its UVs may be the caller's own). keys: NULL, or per box a value; where it is above 0, `mark` gets the vertices.
// *visible: how many faces that is (none: no mesh data). CPU only and the same for every caller, so worker threads may
// make them. False when out of memory
R3DAPI bool R3D_MakeBoxMeshData(const R3D_BoxList *boxes, const R3D_CellItem *items, int count, const unsigned char *hidden,
                                const R3D_MeshData *cube, const int *keys, R3D_BoxVertexFn mark, R3D_MeshData *out, int *visible);

// The six faces of a turned box added to mesh data with room for them (24 vertices, 36 indices): where its instance
// would lie, textured in its own frame
R3DAPI void R3D_AppendTurnedBox(R3D_MeshData *data, const R3D_TurnedBox *box, const R3D_MeshData *cube);

// Unit cubes at the boxes' centres, scaled by their sizes; with a turned box among them also the rotations; with keys
// (per box) also custom = { key, 1, 0, 0 }. False when out of memory (what was loaded is in *out all the same)
R3DAPI bool R3D_LoadBoxInstances(const R3D_BoxList *boxes, const R3D_CellItem *items, int count, const int *keys,
                                 R3D_InstanceBuffer *out);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
