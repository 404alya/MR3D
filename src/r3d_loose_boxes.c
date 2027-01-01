/* r3d_loose_boxes.c -- R3D Loose Boxes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_loose_boxes.h>
#include <r3d/r3d_box_mesh.h>
#include <r3d/r3d_draw.h>
#include <raymath.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "./common/r3d_box_list.h"

static bool IsTurned(Vector3 deg) { return deg.x != 0.0f || deg.y != 0.0f || deg.z != 0.0f; }

static BoundingBox Union(BoundingBox a, BoundingBox b)
{
    return (BoundingBox){ Vector3Min(a.min, b.min), Vector3Max(a.max, b.max) };
}

static int CompareKeys(const void *pa, const void *pb)
{
    long long a = *(const long long *)pa, b = *(const long long *)pb;
    return (a > b) - (a < b);
}

void R3D_UnloadLooseBoxes(R3D_LooseBoxes *b)
{
    if (b->instances.capacity > 0) R3D_UnloadInstanceBuffer(b->instances);
    for (int r = 0; r < b->rangeCount; r++) R3D_UnloadMesh(b->ranges[r].turned);
    R3D_UnloadMeshData(b->cube);
    free(b->box);
    free(b->ranges);
    memset(b, 0, sizeof(*b));
}

bool R3D_LoadLooseBoxes(const R3D_BoxList *boxes, const int *which, int count, bool meshTurned, R3D_LooseBoxes *b)
{
    memset(b, 0, sizeof(*b));
    b->meshTurned = meshTurned;
    size_t room = count > 0 ? (size_t)count : 1;
    long long *key = malloc(sizeof(long long) * room);
    b->box = malloc(sizeof(int) * room);
    b->ranges = calloc(room, sizeof(R3D_LooseRange));
    if (!key || !b->box || !b->ranges) {
        free(key);
        R3D_UnloadLooseBoxes(b);
        return false;
    }
    int n = 0;
    for (int k = 0; k < count; k++) {
        int m = MaterialOf(boxes, which[k]);
        if (m >= 0) key[n++] = (long long)m << 32 | which[k];
    }
    qsort(key, (size_t)n, sizeof(long long), CompareKeys);
    for (int k = 0; k < n; k++) {
        int m = (int)(key[k] >> 32);
        b->box[b->count++] = (int)(key[k] & 0xFFFFFFFF);
        if (b->rangeCount == 0 || b->ranges[b->rangeCount - 1].group != m)
            b->ranges[b->rangeCount++] = (R3D_LooseRange){ .group = m, .first = k };
        b->ranges[b->rangeCount - 1].count++;
    }
    free(key);
    if (b->count == 0) return true;
    // (with rotations: a box may turn; identity draws as without them)
    b->instances = R3D_LoadInstanceBuffer(b->count, R3D_INSTANCE_POSITION | R3D_INSTANCE_ROTATION | R3D_INSTANCE_SCALE);
    if (meshTurned) b->cube = R3D_GenMeshDataCube(1.0f, 1.0f, 1.0f);
    if (b->instances.capacity >= b->count) return true;
    R3D_UnloadLooseBoxes(b);
    return false;
}

// The turned boxes of a merged material as one mesh of their faces
static void MeshTurned(const R3D_LooseBoxes *b, R3D_LooseRange *r, const R3D_BoxList *boxes, const R3D_LooseCalls *calls)
{
    R3D_UnloadMesh(r->turned);
    r->turned = (R3D_Mesh){ 0 };
    if (!Merges(boxes, r->group) || b->cube.vertexCount != 24) return;
    int n = 0;
    for (int k = 0; k < r->count; k++) n += IsTurned(calls->pose(calls->ctx, b->box[r->first + k]).rotationDeg);
    if (n == 0) return;
    R3D_MeshData md = R3D_LoadMeshData(24 * n, 36 * n);
    BoundingBox tb = { { INFINITY, INFINITY, INFINITY }, { -INFINITY, -INFINITY, -INFINITY } };
    for (int k = 0; md.vertices && md.indices && k < r->count; k++) {
        int box = b->box[r->first + k];
        R3D_BoxPose at = calls->pose(calls->ctx, box);
        if (!IsTurned(at.rotationDeg)) continue;
        Vector3 h = Vector3Scale(at.size, 0.5f);
        R3D_TurnedBox t;
        BoundingBox around;
        R3D_MakeTurnedBox((BoundingBox){ Vector3Subtract(at.position, h), Vector3Add(at.position, h) }, at.rotationDeg, &t, &around);
        R3D_AppendTurnedBox(&md, &t, calls->cube(calls->ctx, r->group, &b->cube));
        tb = Union(tb, boxes->bounds[box]);
    }
    if (md.vertices && md.indices) {
        r->turnedBounds = tb;
        r->turned = R3D_LoadMesh(R3D_PRIMITIVE_TRIANGLES, md, &r->turnedBounds);
    }
    R3D_UnloadMeshData(md);
}

void R3D_UpdateLooseBoxes(R3D_LooseBoxes *b, const R3D_BoxList *boxes, const R3D_LooseCalls *calls, const unsigned char *hide)
{
    if (b->count == 0) return;
    Vector3 *pos = R3D_MapInstances(b->instances, R3D_INSTANCE_POSITION, false);
    Vector3 *scl = R3D_MapInstances(b->instances, R3D_INSTANCE_SCALE, false);
    Quaternion *rot = R3D_MapInstances(b->instances, R3D_INSTANCE_ROTATION, false);
    for (int k = 0; pos && scl && rot && k < b->count; k++) {
        int box = b->box[k];
        R3D_BoxPose at = calls->pose(calls->ctx, box);
        bool turned = IsTurned(at.rotationDeg);
        pos[k] = at.position;
        rot[k] = turned ? TurnRotation(at.rotationDeg) : QuaternionIdentity();
        scl[k] = (hide && hide[box]) || (turned && b->meshTurned && Merges(boxes, MaterialOf(boxes, box))) ? Vector3Zero() : at.size;
    }
    R3D_UnmapInstances(b->instances, (pos ? R3D_INSTANCE_POSITION : 0) | (scl ? R3D_INSTANCE_SCALE : 0) | (rot ? R3D_INSTANCE_ROTATION : 0));
    for (int i = 0; i < b->rangeCount; i++) {
        R3D_LooseRange *r = &b->ranges[i];
        r->bounds = boxes->bounds[b->box[r->first]];
        for (int k = 1; k < r->count; k++) r->bounds = Union(r->bounds, boxes->bounds[b->box[r->first + k]]);
        if (b->meshTurned) MeshTurned(b, r, boxes, calls);
    }
}

void R3D_DrawLooseBoxes(const R3D_LooseBoxes *b, R3D_BoxLookFn lookFor, void *ctx, R3D_InstanceBuffer unit, R3D_Layer layer)
{
    for (int i = 0; i < b->rangeCount; i++) {
        const R3D_LooseRange *r = &b->ranges[i];
        R3D_BoxLook look = lookFor(ctx, r->group);
        R3D_Mesh cube = look.cube, turned = r->turned;
        cube.layerMask = turned.layerMask = layer;
        if (look.noShadow) cube.shadowCastMode = turned.shadowCastMode = R3D_SHADOW_CAST_DISABLED;
        R3D_BeginCluster(r->bounds);
        R3D_DrawMeshInstancedEx(cube, look.material, b->instances, r->first, r->count);
        R3D_EndCluster();
        if (turned.vertexCount <= 0) continue;
        R3D_BeginCluster(r->turnedBounds);
        R3D_DrawMeshInstancedEx(turned, look.material, unit, 0, 1);
        R3D_EndCluster();
    }
}
