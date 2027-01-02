/* r3d_prepared_mesh.h -- R3D Prepared Meshes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// What a mesh needs besides its triangles before it is drawn: its simplified levels (r3d_lod.h), and how dense its texture
// coordinates are (r3d_texture_stream.h). Made from the mesh, or taken from data stored earlier, for instance in a texture
// pack. Stored ones are found by a hash of the vertices and indices, so they are never used for another mesh. No OpenGL:
// any thread may prepare any mesh.
// Reference: docs/texture_pack.md
#ifndef R3D_PREPARED_MESH_H
#define R3D_PREPARED_MESH_H

#include "./r3d_lod.h"
#include "./r3d_mesh_data.h"
#include "./r3d_platform.h"
#include "./r3d_scene_draw.h"

typedef struct {
    int mesh;                       // the caller's: which one of the model
    int levels;                     // how many of level[] there are
    R3D_LodLevel level[R3D_MESH_LEVEL_MAX];
    float uvDensity;                // R3D_GetMeshUvDensity of the mesh and its levels; 0: not asked for
    unsigned long long hash;        // of the mesh, 0: not asked for
    bool stored;                    // the levels are in the stored data, which has to stay as long as they are used
} R3D_PreparedMesh;

#ifdef __cplusplus
extern "C" {
#endif

// How little the texture coordinates of these triangles change per metre: per triangle the direction they change most
// in, and of those the smallest. A pixel on them then spans at least that much of a texture (texture streaming).
// Triangles without an area are never drawn and don't count; one whose corners share a coordinate makes it 0
R3DAPI float R3D_GetMeshUvDensity(const R3D_MeshData *data, const uint32_t *indices, int count);

// Prepares mesh `mesh` of a model: from `stored`, `size` bytes R3D_StoreMeshes made of that model (NULL: none), or anew
// when they are of another mesh, of another version or damaged. full: also the hash and the density, which storing and
// texture streaming need
R3DAPI R3D_PreparedMesh R3D_PrepareMesh(const R3D_MeshData *data, int mesh, void *stored, size_t size, bool full);
R3DAPI void R3D_UnloadPreparedMesh(R3D_PreparedMesh *mesh);

// The prepared meshes of a model as data to store (malloc's, *size bytes). NULL when out of memory
R3DAPI void *R3D_StoreMeshes(const R3D_PreparedMesh *meshes, int count, size_t *size);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
