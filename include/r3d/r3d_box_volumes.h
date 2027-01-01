/* r3d_box_volumes.h -- R3D Box Volumes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Volumes baked on the CPU from a scene's boxes: the distance to the nearest box (R3D_SetWorldOcclusion) and how much
// sky each place sees (R3D_SetSkyVisibility). Models and other shapes are not in them: their bounds are no stand-in
// for their shape.
#ifndef R3D_BOX_VOLUMES_H
#define R3D_BOX_VOLUMES_H

#include "./r3d_platform.h"
#include <raylib.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define R3D_BOX_DISTANCE_MIN    (-1.0f)     // m: what a voxel of the occlusion volume can hold
#define R3D_BOX_DISTANCE_MAX    4.0f

// A box turned about its centre
typedef struct {
    Vector3 center;         // world
    Vector3 size;           // along its own axes
    Vector3 rotationDeg;    // yaw, pitch, roll it was made from (R = Ry * Rx * Rz). Only `axis` is read here
    Vector3 axis[3];        // its own x, y, z axes in the world: the columns of R (unit)
} R3D_TurnedBox;

// The boxes of a scene; the arrays stay the caller's
typedef struct {
    int count;
    const BoundingBox *bounds;          // in the world (of a turned box: the box around it)
    const int *turnedOf;                // per box its place in `turned`, -1: axis-aligned (NULL: all are)
    const R3D_TurnedBox *turned;
    int turnedCount;
    const unsigned char *moving;        // per box: part of something that moves, in no baked volume (NULL: none)
    const unsigned char *absent;        // per box: not in the scene now (NULL: all are)
    // Only for the faces (r3d_box_faces.h). Both may be fields of larger records (stride in bytes)
    const int *material;                // per box its material; outside 0 .. materialCount - 1: in no mesh
    size_t materialStride;
    int materialCount;
    const bool *merges;                 // per material: its boxes are drawn as one mesh of their visible faces
    const bool *occludes;               // per material: opaque and solid, a box of it hides what it covers
    size_t flagStride;
} R3D_BoxList;

// The distance volume as last uploaded. Its bytes are needed only for R3D_UpdateBoxOcclusion
typedef struct {
    unsigned char *grid;                // NULL: none kept
    int dim[3];
    BoundingBox region;
    float voxel, intensity;
} R3D_BoxOcclusion;

typedef struct R3D_SkyBakeAhead R3D_SkyBakeAhead;

#ifdef __cplusplus
extern "C" {
#endif

// A turned box from the box as written (its corners before the turn, in any order) and its turn about its centre; around:
// the axis-aligned box of its eight turned corners
R3DAPI void R3D_MakeTurnedBox(BoundingBox written, Vector3 rotationDeg, R3D_TurnedBox *box, BoundingBox *around);

// The region cut to the GPU's 3D texture size on every axis, around `center`. what: names it in the log
R3DAPI BoundingBox R3D_ClampVolumeRegion(BoundingBox region, Vector3 center, float voxel, const char *what);

// The bounds and 2 m more, cut the same way, then shrunk around `center` until they fit `budget` voxels
R3DAPI BoundingBox R3D_FitVolumeRegion(BoundingBox bounds, Vector3 center, float voxel, double budget, const char *what);

// Voxels per axis of a region
R3DAPI void R3D_GetVolumeSize(BoundingBox region, float voxel, int dim[3]);

// Bakes the distance volume and uploads it (R3D_SetWorldOcclusion). False when out of memory (logged)
R3DAPI bool R3D_BakeBoxOcclusion(R3D_BoxOcclusion *o, const R3D_BoxList *boxes, BoundingBox region, const int dim[3], float voxel,
                                 float intensity);

// Works the voxels near the changed boxes out again, from every box (the same bytes as a full bake), and uploads the
// volume. False when out of memory
R3DAPI bool R3D_UpdateBoxOcclusion(R3D_BoxOcclusion *o, const R3D_BoxList *boxes, const BoundingBox *changed, int count);

// Frees the kept bytes; the uploaded volume stays (R3D_ClearWorldOcclusion)
R3DAPI void R3D_FreeBoxOcclusion(R3D_BoxOcclusion *o);

// The fingerprint of everything the sky bake reads: equal ones mean the same volume. Never 0. Programs store it in files:
// it changes only with the bake's results
R3DAPI unsigned long long R3D_GetSkyVolumeKey(const R3D_BoxList *boxes, BoundingBox region, const int dim[3], float voxel);

// Bakes a sky-visibility volume for R3D_SetSkyVisibility: a value and an edge word per voxel. False when out of memory (logged)
R3DAPI bool R3D_BakeSkyVolume(const R3D_BoxList *boxes, BoundingBox region, const int dim[3], float voxel, unsigned char *out, uint16_t *edge);

// The same on a thread of its own, from a copy of the boxes. NULL when it can't be started
R3DAPI R3D_SkyBakeAhead *R3D_StartSkyBake(const R3D_BoxList *boxes, BoundingBox region, const int dim[3], float voxel);

// Waits for it, and frees it. True when it is the volume with this fingerprint: *out and *edge (malloc'd) are then replaced
R3DAPI bool R3D_TakeSkyBake(R3D_SkyBakeAhead *bake, unsigned long long key, unsigned char **out, uint16_t **edge);

// Ends one nobody takes, and frees it (NULL: nothing)
R3DAPI void R3D_DropSkyBake(R3D_SkyBakeAhead *bake);

// A volume's n bytes packed for a file (stride: the bytes of a z slice): malloc'd, *size bytes. NULL when out of memory
R3DAPI unsigned char *R3D_PackVolume(const unsigned char *bytes, size_t n, size_t stride, size_t *size);

// The opposite. False when the size bytes at src aren't exactly such a packing of n bytes
R3DAPI bool R3D_UnpackVolume(const unsigned char *src, size_t size, unsigned char *dst, size_t n, size_t stride);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
