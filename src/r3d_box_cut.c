/* r3d_box_cut.c -- R3D Box Cut
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_box_cut.h>
#include <raymath.h>
#include <stdlib.h>
#include <string.h>
#include "./common/r3d_box_list.h"

static bool Touch(BoundingBox a, BoundingBox b)
{
    return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y && a.min.z <= b.max.z &&
           a.max.z >= b.min.z;
}

void R3D_FreeBoxCut(R3D_BoxCut *o)
{
    free(o->hidden); free(o->ranges); free(o->meshes); free(o->shared);
    free(o->group); free(o->slot); free(o->scale);
    memset(o, 0, sizeof(*o));
}

// The first place of a group in `order`
static int GroupStart(const R3D_BoxDraws *d, int group)
{
    int at = 0;
    for (int m = 0; m < group; m++) at += d->counts[m];
    return at;
}

// The cut's ranges built again from their boxes minus those in skip; the meshes they had stay in o->meshes
static bool RebuildRanges(const R3D_BoxDraws *d, const R3D_BoxCut *o, const unsigned char *skip, const R3D_MeshData *cube,
                          const R3D_BoxCutCalls *calls)
{
    bool ok = true;
    R3D_CellItem *items = malloc(sizeof(R3D_CellItem) * (d->boxes.count > 0 ? (size_t)d->boxes.count : 1));
    if (!items) return false;
    for (int k = 0; k < o->rangeCount && ok; k++) {
        R3D_DrawRange *R = &d->ranges[o->ranges[k]];
        int at = GroupStart(d, R->group);
        R3D_DrawRange t = *R;
        t.mesh = (R3D_Mesh){ 0 };
        t.count = 0;
        for (int j = 0; j < R->count; j++) {
            int b = d->order[at + R->first + j];
            if (!skip[b]) items[t.count++] = (R3D_CellItem){ .group = R->group, .index = b, .bounds = d->boxes.bounds[b] };
        }
        ok = t.count == 0 || calls->mesh(calls->ctx, &t, items, cube);
        R->mesh = t.mesh;
        R->shared = false;              // (its own mesh now)
    }
    free(items);
    return ok;
}

static void SetScale(R3D_InstanceBuffer buffer, int slot, Vector3 scale)
{
    Vector3 *scl = R3D_MapInstances(buffer, R3D_INSTANCE_SCALE, false);
    if (!scl) return;
    scl[slot] = scale;
    R3D_UnmapInstances(buffer, R3D_INSTANCE_SCALE);
}

static bool CutMerged(const R3D_BoxDraws *d, const int *which, int count, const unsigned char *skip, const R3D_BoxCutCalls *calls,
                      R3D_BoxCut *o)
{
    const R3D_BoxList *boxes = &d->boxes;
    size_t all = (size_t)boxes->count;
    R3D_MeshData cube = R3D_GenMeshDataCube(1.0f, 1.0f, 1.0f);
    int *near = malloc(sizeof(int) * all), nearCount = 0;
    o->hidden = malloc(all);
    if (o->hidden) memcpy(o->hidden, d->hidden, all);       // (the undo copies it back)
    bool ok = near && o->hidden && cube.vertexCount == 24;
    for (int b = 0; ok && b < boxes->count; b++) {
        int m = MaterialOf(boxes, b);
        if (skip[b] || m < 0 || !Merges(boxes, m)) continue;
        bool touches = false;
        for (int i = 0; i < count && !touches; i++) touches = Touch(boxes->bounds[b], boxes->bounds[which[i]]);
        if (touches) near[nearCount++] = b;
    }
    R3D_FaceGrid grid;
    if (ok && nearCount > 0 && (ok = R3D_BuildFaceGrid(boxes, skip, &grid))) {
        ok = R3D_FindHiddenFacesOf(boxes, &grid, &cube, near, nearCount, d->hidden);
        R3D_FreeFaceGrid(&grid);
    }
    // the ranges of the boxes and of every box whose faces changed
    size_t most = (size_t)(count + nearCount);
    o->ranges = malloc(sizeof(int) * most);
    o->meshes = malloc(sizeof(R3D_Mesh) * most);
    o->shared = malloc(sizeof(bool) * most);
    ok = ok && o->ranges && o->meshes && o->shared;
    for (int k = 0; ok && k < count + nearCount; k++) {
        int b = k < count ? which[k] : near[k - count], r = d->rangeOf[b];
        if (r < 0 || !Merges(boxes, MaterialOf(boxes, b))) continue;
        if (k >= count && d->hidden[b] == o->hidden[b]) continue;
        bool seen = false;
        for (int j = 0; j < o->rangeCount && !seen; j++) seen = o->ranges[j] == r;
        if (seen) continue;
        o->meshes[o->rangeCount] = d->ranges[r].mesh;
        o->shared[o->rangeCount] = d->ranges[r].shared;
        o->ranges[o->rangeCount++] = r;
    }
    ok = ok && RebuildRanges(d, o, skip, &cube, calls);
    free(near);
    R3D_UnloadMeshData(cube);
    return ok;
}

bool R3D_CutBoxes(const R3D_BoxDraws *d, const int *which, int count, const unsigned char *skip, const R3D_BoxCutCalls *calls,
                  R3D_BoxCut *o)
{
    memset(o, 0, sizeof(*o));
    size_t room = count > 0 ? (size_t)count : 1;
    o->group = malloc(sizeof(int) * room);
    o->slot = malloc(sizeof(int) * room);
    o->scale = malloc(sizeof(Vector3) * room);
    if (!o->group || !o->slot || !o->scale) return false;

    bool merged = false;
    for (int i = 0; i < count; i++) {
        int b = which[i], m = MaterialOf(&d->boxes, b);
        if (m < 0) continue;
        if (Merges(&d->boxes, m)) { merged = true; continue; }
        int slot = -1, at = GroupStart(d, m);
        for (int k = 0; k < d->counts[m] && slot < 0; k++) if (d->order[at + k] == b) slot = k;
        if (slot < 0) continue;
        Vector3 *scl = R3D_MapInstances(d->instances[m], R3D_INSTANCE_SCALE, false);
        if (!scl) continue;
        o->group[o->slotCount] = m;
        o->slot[o->slotCount] = slot;
        o->scale[o->slotCount++] = scl[slot];
        scl[slot] = Vector3Zero();
        R3D_UnmapInstances(d->instances[m], R3D_INSTANCE_SCALE);
    }
    return !merged || !d->hidden || CutMerged(d, which, count, skip, calls, o);
}

void R3D_UndoBoxCut(const R3D_BoxDraws *d, const R3D_BoxCut *o)
{
    for (int k = 0; k < o->rangeCount; k++) {
        R3D_DrawRange *R = &d->ranges[o->ranges[k]];
        if (memcmp(&R->mesh, &o->meshes[k], sizeof(R3D_Mesh)) != 0) R3D_UnloadMesh(R->mesh);    // (not rebuilt: it is the original)
        R->mesh = o->meshes[k];
        R->shared = o->shared[k];
    }
    if (o->hidden && d->hidden) memcpy(d->hidden, o->hidden, (size_t)d->boxes.count);
    for (int k = 0; k < o->slotCount; k++) SetScale(d->instances[o->group[k]], o->slot[k], o->scale[k]);
}

void R3D_KeepBoxCut(const R3D_BoxDraws *d, const R3D_BoxCutCalls *calls, R3D_BoxCut *o)
{
    for (int k = 0; k < o->rangeCount; k++)
        if (!o->shared[k] && memcmp(&d->ranges[o->ranges[k]].mesh, &o->meshes[k], sizeof(R3D_Mesh)) != 0)
            calls->unload(calls->ctx, o->meshes[k]);
    R3D_FreeBoxCut(o);
}
