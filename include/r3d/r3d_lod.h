/* r3d_lod.h -- R3D Mesh Levels of Detail
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Automatic mesh levels of detail: quadric edge collapse onto existing vertices, so every level is only a new
// index list into the mesh's own vertex buffer. Plain C11 on libc + libm (no raylib, no R3D, no editor), no
// global state: any thread may build levels of any mesh.
// Reference: docs/lod.md
#ifndef R3D_LOD_H
#define R3D_LOD_H

#include "./r3d_platform.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// A triangle mesh read through strided pointers. A stride is the number of bytes from one vertex's value to
// the next; 0 = tightly packed (3 floats, 2 for uv).
typedef struct {
    const float *positions;         // x y z per vertex
    const float *normals;           // x y z per vertex, or NULL
    const float *uvs;               // u v per vertex, or NULL
    int positionStride, normalStride, uvStride;
    int vertexCount;
    const uint32_t *indices;        // 3 per triangle
    int indexCount;
} R3D_LodMesh;

#define R3D_LOD_MAX_LEVELS 8
#define R3D_LOD_VERSION    1        // raised when R3D_BuildLodLevels makes other levels of the same mesh: stored ones are then stale

// A field left 0 takes its default
typedef struct {
    float ratios[R3D_LOD_MAX_LEVELS];    // triangle targets as parts of the input, descending; default .5 .25 .12 .05
    int ratioCount;
    int minTriangles;               // meshes with fewer triangles get no level; default 128
    float maxError;                 // largest error of a level, as a part of the bounds' diagonal; default 0.15
    float normalAngle;              // degrees: normals closer than this at one position are one; default 2
} R3D_LodOptions;

typedef struct {
    unsigned int *indices;          // into the input's vertices
    int indexCount;
    float error;                    // model units: how far this level is from the input in shape, shading, texture
                                    // and (parts with an open border) covered area
} R3D_LodLevel;

enum { R3D_LOD_ERR_INPUT = -1, R3D_LOD_ERR_MEMORY = -2 };

// Fills out[0 .. n-1], finest first, and returns n (0: nothing to gain), or R3D_LOD_ERR_INPUT (a count that isn't a
// multiple of 3, an index out of range, a position that isn't finite) / R3D_LOD_ERR_MEMORY. opt NULL = defaults.
R3DAPI int R3D_BuildLodLevels(const R3D_LodMesh *mesh, const R3D_LodOptions *opt, R3D_LodLevel *out, int maxLevels);

// Frees the index lists of <count> levels and zeroes them
R3DAPI void R3D_FreeLodLevels(R3D_LodLevel *levels, int count);

// The eye distance from which a level's error covers at most <pixels> pixels on screen
R3DAPI float R3D_GetLodSwitchDistance(float error, float pixels, float renderHeight, float fovyDeg);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
