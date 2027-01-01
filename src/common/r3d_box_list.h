/* r3d_box_list.h -- R3D Box List Readers
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#ifndef R3D_COMMON_BOX_LIST_H
#define R3D_COMMON_BOX_LIST_H

#include <r3d/r3d_box_volumes.h>
#include <raymath.h>
#include <math.h>
#include <stddef.h>

static inline const R3D_TurnedBox *TurnedOf(const R3D_BoxList *d, int b)
{
    return d->turnedOf && d->turnedOf[b] >= 0 ? &d->turned[d->turnedOf[b]] : NULL;
}

static inline bool LeftOut(const R3D_BoxList *d, int b)
{
    return (d->moving && d->moving[b]) || (d->absent && d->absent[b]);
}

static inline int MaterialOf(const R3D_BoxList *d, int b)
{
    int m = *(const int *)(const void *)((const char *)d->material + (size_t)b * d->materialStride);
    return m >= 0 && m < d->materialCount ? m : -1;
}

static inline bool Merges(const R3D_BoxList *d, int m)
{
    return *(const bool *)(const void *)((const char *)d->merges + (size_t)m * d->flagStride);
}

static inline bool Occludes(const R3D_BoxList *d, int m)
{
    return *(const bool *)(const void *)((const char *)d->occludes + (size_t)m * d->flagStride);
}

// The second largest of a size's three
static inline float SecondExtent(Vector3 e)
{
    return fmaxf(fminf(e.x, e.y), fminf(fmaxf(e.x, e.y), e.z));
}

// The layout face (+x -x +y -y +z -z = 0..5) of a unit normal along one axis
static inline int FaceOfNormal(Vector3 n)
{
    int axis = fabsf(n.x) > 0.5f ? 0 : fabsf(n.y) > 0.5f ? 1 : 2;
    float v = axis == 0 ? n.x : axis == 1 ? n.y : n.z;
    return 2 * axis + (v < 0.0f);
}

// R = Ry * Rx * Rz of yaw, pitch, roll in degrees (the same code as the models' rotation)
static inline Quaternion TurnRotation(Vector3 deg)
{
    Quaternion qy = QuaternionFromAxisAngle((Vector3){ 0, 1, 0 }, deg.x * DEG2RAD);
    Quaternion qx = QuaternionFromAxisAngle((Vector3){ 1, 0, 0 }, deg.y * DEG2RAD);
    Quaternion qz = QuaternionFromAxisAngle((Vector3){ 0, 0, 1 }, deg.z * DEG2RAD);
    return QuaternionNormalize(QuaternionMultiply(QuaternionMultiply(qy, qx), qz));
}

#endif
