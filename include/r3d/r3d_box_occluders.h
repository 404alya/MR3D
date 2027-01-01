/* r3d_box_occluders.h -- R3D Box Occluders
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Leaves out draws that stand completely behind a scene's large boxes. Each frame the solid boxes that cover the most of
// the picture go into a small depth buffer on the CPU (r3d_occlusion.h), and a draw is asked about by its bounds. Any
// choice of boxes is right, a better one only hides more.
//
// For each view: R3D_BeginBoxOccluders, R3D_IsBehindBoxes for the draws, then `on` = false.
#ifndef R3D_BOX_OCCLUDERS_H
#define R3D_BOX_OCCLUDERS_H

#include "./r3d_box_levels.h"
#include "./r3d_frustum.h"
#include "./r3d_occlusion.h"

#define R3D_OCCLUDER_MAX    256         // occluders a frame, those that cover the most first

typedef struct { float cover; int at; } R3D_OccluderPick;       // at: in R3D_BoxOccluders.boxes

typedef struct { BoundingBox bounds; int box; } R3D_OccluderBox;

// Boxes [first, first + count) of R3D_BoxOccluders.boxes; side: the largest side of any of them across each axis (m2)
typedef struct { BoundingBox bounds; float side[3]; int first, count; } R3D_OccluderBlock;

typedef struct {
    bool on;                            // the buffer holds a view: R3D_IsBehindBoxes answers for it
    int asked, hidden;                  // the draws since R3D_BeginBoxOccluders
    int pause;                          // frames to draw without it (R3D_RateBoxOccluders); the caller counts it down
    R3D_OcclusionBuffer buffer;
    R3D_OccluderBox *boxes;             // the boxes that can be occluders, neighbours together
    int boxCount;
    R3D_OccluderBlock *blocks;
    int blockCount;
    R3D_OccluderPick picks[R3D_OCCLUDER_MAX];   // the last frame's: a heap, the one that covers the least first
    int pickCount;
    int turn;                           // the candidates are looked through in several frames, unless the view jumps
    R3D_OcclusionView view;             // the last frame's
    int faceBit[6];                     // the unit cube's face f as a bit of R3D_AddOcclusionBox's faces
} R3D_BoxOccluders;

// Which faces of the boxes are drawn now. With neither hidden nor levels no box is an occluder
typedef struct {
    const unsigned char *absent, *moving;   // per box: not drawn where it stands (each NULL: all are)
    const unsigned char *hidden;            // the faces left out (R3D_FindHiddenFaces), or NULL
    const R3D_BoxLevels *levels;            // ... by the levels, or NULL
} R3D_BoxOccluderFaces;

#ifdef __cplusplus
extern "C" {
#endif

// Lists the boxes that can be occluders; `solid`: per material, every pixel of its boxes is drawn. Again whenever the
// boxes or materials change. False when out of memory: don't begin a view then. Start from a zeroed struct
R3DAPI bool R3D_SetBoxOccluders(R3D_BoxOccluders *occluders, const R3D_BoxList *boxes, const unsigned char *solid);
R3DAPI void R3D_FreeBoxOccluders(R3D_BoxOccluders *occluders);

// Fills the buffer for a view. False: nothing is hidden
R3DAPI bool R3D_BeginBoxOccluders(R3D_BoxOccluders *occluders, const R3D_BoxOccluderFaces *faces, const R3D_OcclusionView *view);

// Whether what is drawn within these bounds certainly stands behind the boxes
R3DAPI bool R3D_IsBehindBoxes(R3D_BoxOccluders *occluders, BoundingBox bounds);

// After a frame's draws: where next to nothing stands behind the boxes (an open place, a small scene) the test costs
// more than it saves: sets `pause`
R3DAPI void R3D_RateBoxOccluders(R3D_BoxOccluders *occluders);

// A camera's place, direction and height, with rlgl's clip distances. halfWidth is left to the caller, from the picture's
// shape: halfHeight * aspect
R3DAPI R3D_OcclusionView R3D_GetCameraOcclusionView(Camera3D camera);

// The view of a camera in the frustum that is drawn. False when the two don't belong together
R3DAPI bool R3D_GetFrustumOcclusionView(Camera3D camera, const R3D_Frustum *frustum, R3D_OcclusionView *view);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
