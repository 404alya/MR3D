/* r3d_occlusion.h -- R3D Occlusion Test on the CPU
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// What stands completely behind large boxes: a small depth buffer on the CPU, filled with boxes that are solid
// and really drawn (occluders), then asked about the bounds of other draws. Every rounding goes to "visible".
// Plain C11 on libc + libm (no raylib, no R3D), no global state.
// Reference: docs/occlusion.md
#ifndef R3D_OCCLUSION_H
#define R3D_OCCLUSION_H

#include "./r3d_platform.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// A camera: right, up and forward are unit vectors at right angles
typedef struct {
    double eye[3], right[3], up[3], forward[3];
    double halfWidth, halfHeight;   // perspective: tangents of half the view angles; orthographic: metres
    double nearPlane, farPlane;     // the clip planes
    bool orthographic;
} R3D_OcclusionView;

#define R3D_OCCLUSION_TILE 8

// One view's buffer; { 0 } before its first use
typedef struct {
    R3D_OcclusionView view;
    int width, height;
    float *value;                   // per pixel how near the cover is (R3D_BeginOcclusion: nothing covers it yet)
    float *tile;                    // the least value of each R3D_OCCLUSION_TILE x R3D_OCCLUSION_TILE pixels, valid while `finished`
    bool finished;
    double *left, *right;           // scratch: a box's outline at each pixel row's edge
    double slack;                   // how much nearer a cover has to be, in steps of the renderer's depth buffer
} R3D_OcclusionBuffer;

// Empties the buffer for a view, width x height pixels over the whole picture. False when out of memory
// (nothing is hidden then: don't ask)
R3DAPI bool R3D_BeginOcclusion(R3D_OcclusionBuffer *b, int width, int height, const R3D_OcclusionView *view);

// The faces of a box: +x -x +y -y +z -z (bit 2 * axis, + 1 for the negative side)
#define R3D_OCCLUSION_ALL_FACES 0x3fu

// Adds a solid box of which `faces` are drawn. A side whose face is left out (another box covers it) covers
// nothing here: where its cover meets it, a pixel can show what is behind both. False when the box covers no
// whole pixel, or can't be used: the camera is in it or so near that the near plane may cut it open
R3DAPI bool R3D_AddOcclusionBox(R3D_OcclusionBuffer *b, const float min[3], const float max[3], unsigned faces);

// After the last box: makes the questions faster (they are answered the same without it)
R3DAPI void R3D_FinishOcclusion(R3D_OcclusionBuffer *b);

// Whether everything within the bounds is certainly behind the boxes added so far. Bounds that reach the near
// plane, or are out of the picture, are never hidden
R3DAPI bool R3D_IsOcclusionHidden(const R3D_OcclusionBuffer *b, const float min[3], const float max[3]);

R3DAPI void R3D_FreeOcclusion(R3D_OcclusionBuffer *b);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
