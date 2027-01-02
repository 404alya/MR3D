/* r3d_box_levels.c -- R3D Box Mesh Levels
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_box_levels.h>
#include <r3d/r3d_cells.h>
#include <raymath.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "./common/r3d_box_list.h"

// One more element at the end of a growing array (not cleared); NULL when out of memory
static void *Push(void **array, int *count, int *cap, size_t size)
{
    if (*count >= *cap) {
        int grow = *cap > 0 ? 2 * *cap : 64;
        void *p = realloc(*array, size * (size_t)grow);
        if (!p) return NULL;
        *array = p;
        *cap = grow;
    }
    return (char *)*array + size * (size_t)(*count)++;
}

static bool Keyed(const R3D_BoxLevelSource *src, int m)
{
    return src->keys && src->keyed && *(const bool *)(const void *)((const char *)src->keyed + (size_t)m * src->boxes.flagStride);
}

typedef struct { int x2, z2, x1, z1, group, range; } LodRef;    // a box range in the levels

static int FloorDiv4(int v) { return v >= 0 ? v / 4 : -((3 - v) / 4); }

static int CompareLodRefs1(const void *pa, const void *pb)
{
    const LodRef *a = pa, *b = pb;
    if (a->x2 != b->x2) return a->x2 < b->x2 ? -1 : 1;
    if (a->z2 != b->z2) return a->z2 < b->z2 ? -1 : 1;
    if (a->x1 != b->x1) return a->x1 < b->x1 ? -1 : 1;
    if (a->z1 != b->z1) return a->z1 < b->z1 ? -1 : 1;
    if (a->group != b->group) return a->group < b->group ? -1 : 1;
    return a->range - b->range;
}

static int CompareLodRefs2(const void *pa, const void *pb)
{
    const LodRef *a = pa, *b = pb;
    if (a->x2 != b->x2) return a->x2 < b->x2 ? -1 : 1;
    if (a->z2 != b->z2) return a->z2 < b->z2 ? -1 : 1;
    if (a->group != b->group) return a->group < b->group ? -1 : 1;
    return a->range - b->range;
}

// The mesh of node n and one material at level, from the ranges refs[0..count) (in range order)
static bool LodMeshBuild(const R3D_BoxLevelSource *src, R3D_BoxLevels *L, int level, int n, const LodRef *refs, int count)
{
    const R3D_BoxList *d = &src->boxes;
    int group = refs[0].group, kept = 0, first = L->boxTotal;
    BoundingBox bounds = { 0 };
    for (int k = 0; k < count; k++) {
        const R3D_BoxRange *R = &src->ranges[refs[k].range];
        for (int j = 0; j < R->count; j++) {
            int b = src->order[R->first + j];
            if (d->moving && d->moving[b]) continue;
            if (L->keep[b] < level) { L->dropped[level - 1]++; continue; }
            int *slot = Push((void **)&L->boxes, &L->boxTotal, &L->boxCap, sizeof(*L->boxes));
            if (!slot) return false;
            *slot = b;
            bounds.min = kept ? Vector3Min(bounds.min, d->bounds[b].min) : d->bounds[b].min;
            bounds.max = kept ? Vector3Max(bounds.max, d->bounds[b].max) : d->bounds[b].max;
            kept++;
        }
    }
    R3D_BoxLevelMesh *M = Push((void **)&L->meshes, &L->meshCount, &L->meshCap, sizeof(*L->meshes));
    if (!M) return false;
    *M = (R3D_BoxLevelMesh){ .group = group, .node = n, .first = first, .count = kept, .bounds = bounds };
    if (L->nodes[n].meshCount++ == 0) L->nodes[n].meshFirst = L->meshCount - 1;
    return true;
}

typedef struct { int level, group, node, mesh; } LodSlot;

static int CompareLodSlots(const void *pa, const void *pb)
{
    const LodSlot *a = pa, *b = pb;
    if (a->group != b->group) return a->group - b->group;
    if (a->level != b->level) return a->level - b->level;
    return a->node - b->node;
}

// The level meshes' instances: per level one buffer of the visible faces (by cube face, then
// material, then node, so what is drawn together lies together) and one of the turned boxes
static bool LodUpload(const R3D_BoxLevelSource *src, R3D_BoxLevels *L, const R3D_MeshData *cube)
{
    const R3D_BoxList *d = &src->boxes;
    for (int f = 0; f < 6; f++) L->faceDir[f] = FaceOfNormal(R3D_UnpackNormal(cube->vertices[4 * f].normal));
    size_t count = L->meshCount > 0 ? (size_t)L->meshCount : 1;
    LodSlot *slots = malloc(sizeof(LodSlot) * count);
    L->order = malloc(sizeof(int) * count);
    if (!slots || !L->order) {
        free(slots);
        return false;
    }
    bool painted = false;
    for (int i = 0; i < L->meshCount; i++) {
        R3D_BoxLevelMesh *M = &L->meshes[i];
        slots[i] = (LodSlot){ L->nodes[M->node].level, M->group, M->node, i };
        painted |= Keyed(src, M->group);
        const unsigned char *hidden = L->hidden[L->nodes[M->node].level];
        for (int j = 0; j < M->count; j++) {
            int b = L->boxes[M->first + j];
            if (TurnedOf(d, b)) M->n[6]++;
            else for (int f = 0; f < 6; f++) M->n[f] += !(hidden[b] >> f & 1);
        }
    }
    qsort(slots, (size_t)L->meshCount, sizeof(LodSlot), CompareLodSlots);
    for (int i = 0; i < L->meshCount; i++) L->order[i] = slots[i].mesh;
    free(slots);
    bool ok = true;
    for (int level = 1; ok && level <= 2; level++)
        for (int turn = 0; ok && turn < 2; turn++) {
            int total = 0;
            for (int dir = turn ? 6 : 0; dir < (turn ? 7 : 6); dir++)
                for (int i = 0; i < L->meshCount; i++) {
                    R3D_BoxLevelMesh *M = &L->meshes[L->order[i]];
                    if (L->nodes[M->node].level != level) continue;
                    M->at[dir] = total;
                    total += M->n[dir];
                }
            if (total == 0) continue;
            R3D_InstanceFlags flags = R3D_INSTANCE_POSITION | R3D_INSTANCE_SCALE | (turn ? R3D_INSTANCE_ROTATION : 0) |
                                      (painted ? R3D_INSTANCE_CUSTOM : 0);
            R3D_InstanceBuffer B = R3D_LoadInstanceBuffer(total, flags);
            *(turn ? &L->turned[level - 1] : &L->faces[level - 1]) = B;
            if (B.capacity < total) return false;
            Vector3 *pos = R3D_MapInstances(B, R3D_INSTANCE_POSITION, false);
            Vector3 *scl = R3D_MapInstances(B, R3D_INSTANCE_SCALE, false);
            Quaternion *rot = turn ? R3D_MapInstances(B, R3D_INSTANCE_ROTATION, false) : NULL;
            Vector4 *cus = painted ? R3D_MapInstances(B, R3D_INSTANCE_CUSTOM, false) : NULL;
            ok = pos && scl && (!turn || rot) && (!painted || cus);
            for (int i = 0; ok && i < L->meshCount; i++) {
                const R3D_BoxLevelMesh *M = &L->meshes[L->order[i]];
                if (L->nodes[M->node].level != level) continue;
                // (a keyed material's boxes: their key, and that they have one)
                bool paint = Keyed(src, M->group);
                int fill[7] = { 0 };
                for (int j = 0; j < M->count; j++) {
                    int b = L->boxes[M->first + j];
                    const R3D_TurnedBox *t = TurnedOf(d, b);
                    if ((t != NULL) != (turn != 0)) continue;
                    Vector4 c = { paint ? (float)src->keys[b] : 0.0f, paint ? 1.0f : 0.0f, 0.0f, 0.0f };
                    if (t) {
                        int k = M->at[6] + fill[6]++;
                        pos[k] = t->center;
                        scl[k] = t->size;
                        rot[k] = TurnRotation(t->rotationDeg);
                        if (cus) cus[k] = c;
                        continue;
                    }
                    Vector3 mid = Vector3Scale(Vector3Add(d->bounds[b].min, d->bounds[b].max), 0.5f);
                    Vector3 size = Vector3Subtract(d->bounds[b].max, d->bounds[b].min);
                    for (int f = 0; f < 6; f++) {
                        if (L->hidden[level][b] >> f & 1) continue;
                        int k = M->at[f] + fill[f]++;
                        pos[k] = mid;
                        scl[k] = size;
                        if (cus) cus[k] = c;
                    }
                }
            }
            R3D_UnmapInstances(B, (pos ? R3D_INSTANCE_POSITION : 0) | (scl ? R3D_INSTANCE_SCALE : 0) |
                                  (rot ? R3D_INSTANCE_ROTATION : 0) | (cus ? R3D_INSTANCE_CUSTOM : 0));
        }
    return ok;
}

void R3D_UnloadBoxLevels(R3D_BoxLevels *L)
{
    if (!L || --L->refs > 0) return;
    // (instance buffers are their own GL buffers: unlike a mesh's range in R3D's shared one, a freed
    // one is not handed out again while a draw of it may be pending)
    for (int k = 0; k < 2; k++) {
        if (L->faces[k].capacity > 0) R3D_UnloadInstanceBuffer(L->faces[k]);
        if (L->turned[k].capacity > 0) R3D_UnloadInstanceBuffer(L->turned[k]);
    }
    free(L->nodes);
    free(L->meshes);
    free(L->boxes);
    free(L->keep);
    for (int k = 0; k < 3; k++) free(L->hidden[k]);
    for (int r = 0; L->l0 && r < L->rangeCount; r++) if (L->l0[r].vertexCapacity > 0) R3D_UnloadMesh(L->l0[r]);
    free(L->l0);
    free(L->taken);
    free(L->nodeStart);
    free(L->nodeRanges);
    free(L->l0At);
    free(L->drawOrder);
    R3D_UnloadMeshData(L->cube);
    free(L->rangeNode);
    free(L->order);
    free(L);
}

R3D_BoxLevels *R3D_LoadBoxLevels(const R3D_BoxLevelSource *src)
{
    const R3D_BoxList *d = &src->boxes;
    double t0 = GetTime();
    size_t nb = d->count > 0 ? (size_t)d->count : 1, nr = src->rangeCount > 0 ? (size_t)src->rangeCount : 1;
    R3D_BoxLevels *L = calloc(1, sizeof(R3D_BoxLevels));
    if (!L) return NULL;
    L->refs = 1;
    int *node[2] = { malloc(sizeof(int) * nb), malloc(sizeof(int) * nb) };
    LodRef *refs = malloc(sizeof(LodRef) * nr);
    R3D_MeshData cube = R3D_GenMeshDataCube(1.0f, 1.0f, 1.0f);
    R3D_FaceGrid g = { 0 };
    bool ok = node[0] && node[1] && refs && cube.vertexCount == 24;
    for (int k = 0; k < 3; k++) ok &= (L->hidden[k] = calloc(nb, 1)) != NULL;
    L->keep = malloc(nb);
    L->rangeNode = malloc(sizeof(int) * nr);
    L->rangeCount = src->rangeCount;
    ok &= L->keep && L->rangeNode;
    if (ok) {
        memcpy(L->hidden[0], src->hidden, (size_t)d->count);

        // The ranges in the levels (merged, no box wider than a cell) and their nodes' keys
        int refCount = 0;
        for (int b = 0; b < d->count; b++) { node[0][b] = node[1][b] = -1; L->keep[b] = 2; }
        for (int r = 0; ok && r < src->rangeCount; r++) {
            const R3D_BoxRange *R = &src->ranges[r];
            L->rangeNode[r] = -1;
            if (!Merges(d, R->group) || R->count == 0) continue;
            R3D_CellItem it = R3D_MakeCellItem(R->group, 0, d->bounds[src->order[R->first]], src->cellSize);
            if (it.big) continue;
            LodRef *f = &refs[refCount++];
            *f = (LodRef){ .x1 = FloorDiv4(it.cx), .z1 = FloorDiv4(it.cz), .group = R->group, .range = r };
            f->x2 = FloorDiv4(f->x1);
            f->z2 = FloorDiv4(f->z1);
        }
        qsort(refs, (size_t)refCount, sizeof(LodRef), CompareLodRefs1);

        // Nodes: level 2 first, then level 1 in the same order
        for (int level = 2; ok && level >= 1; level--) {
            int parent = -1, n = -1;
            for (int k = 0; ok && k < refCount; k++) {
                const LodRef *f = &refs[k], *prev = k ? &refs[k - 1] : NULL;
                bool new2 = !prev || f->x2 != prev->x2 || f->z2 != prev->z2;
                parent += level == 1 && new2;
                if (new2 || (level == 1 && (f->x1 != prev->x1 || f->z1 != prev->z1))) {
                    R3D_BoxLevelNode *N = Push((void **)&L->nodes, &L->nodeCount, &L->nodeCap, sizeof(*L->nodes));
                    if (!(ok = N != NULL)) break;
                    *N = (R3D_BoxLevelNode){ .level = level, .parent = level == 1 ? parent : -1,
                                    .bounds = { { INFINITY, INFINITY, INFINITY }, { -INFINITY, -INFINITY, -INFINITY } } };
                    n = L->nodeCount - 1;
                }
                const R3D_BoxRange *R = &src->ranges[f->range];
                if (level == 1) L->rangeNode[f->range] = n;
                for (int j = 0; j < R->count; j++) {
                    int b = src->order[R->first + j];
                    node[level - 1][b] = n;
                    if (d->moving && d->moving[b]) continue;
                    L->nodes[n].bounds.min = Vector3Min(L->nodes[n].bounds.min, d->bounds[b].min);
                    L->nodes[n].bounds.max = Vector3Max(L->nodes[n].bounds.max, d->bounds[b].max);
                    if (level != 1) continue;
                    // its second largest size decides which levels keep it (R3D_KeepBoxClusters adds
                    // the small boxes that are parts of bigger things)
                    const R3D_TurnedBox *t = TurnedOf(d, b);
                    float second = SecondExtent(t ? t->size : Vector3Subtract(d->bounds[b].max, d->bounds[b].min));
                    L->keep[b] = second >= R3D_BOX_LEVEL_SIZE_2 ? 2 : second >= R3D_BOX_LEVEL_SIZE_1 ? 1 : 0;
                }
            }
        }

        for (int level = 1; ok && level <= 2; level++)
            ok = R3D_KeepBoxClusters(d, L->keep, level, level == 1 ? R3D_BOX_LEVEL_SIZE_1 : R3D_BOX_LEVEL_SIZE_2);

        // Kept everywhere: what hides a face across nodes. Then each level's hidden faces
        const R3D_FaceGrid *grid = src->grid && !d->moving ? src->grid : &g;     // (given: without what moves left out)
        if (ok && grid == &g) ok = R3D_BuildFaceGrid(d, d->moving, &g);
        ok = ok && R3D_KeepNodeOccluders(d, grid, &cube, L->hidden[0], node[0], L->keep);
        for (int level = 1; ok && level <= 2; level++)
            ok = R3D_FindLevelHiddenFaces(d, grid, &cube, level, L->keep, node[level - 1], L->hidden[level]);

        // The meshes, node by node
        for (int level = 1; ok && level <= 2; level++) {
            if (level == 2) qsort(refs, (size_t)refCount, sizeof(LodRef), CompareLodRefs2);
            for (int k = 0, end; ok && k < refCount; k = end) {
                int r = refs[k].range;
                int n = level == 1 ? L->rangeNode[r] : L->nodes[L->rangeNode[r]].parent;
                for (end = k + 1; end < refCount && refs[end].group == refs[k].group; end++) {
                    int q = L->rangeNode[refs[end].range];
                    if ((level == 1 ? q : L->nodes[q].parent) != n) break;
                }
                ok = LodMeshBuild(src, L, level, n, refs + k, end - k);
            }
        }
        ok = ok && LodUpload(src, L, &cube);
        // What level 0 is streamed with
        if (ok) {
            L->l0 = calloc(nr, sizeof(R3D_Mesh));
            L->taken = calloc(nr, 1);
            L->l0At = malloc(sizeof(int) * nr);
            L->drawOrder = malloc(sizeof(int) * nb);
            L->nodeStart = calloc((size_t)L->nodeCount + 1, sizeof(int));
            L->nodeRanges = malloc(sizeof(int) * nr);
            ok = L->l0 && L->taken && L->l0At && L->drawOrder && L->nodeStart && L->nodeRanges;
        }
        if (ok) {
            memcpy(L->drawOrder, src->order, sizeof(int) * (size_t)src->orderCount);
            for (int r = 0; r < src->rangeCount; r++) {
                L->l0At[r] = src->ranges[r].first;
                if (L->rangeNode[r] >= 0) L->nodeStart[L->rangeNode[r] + 1]++;
            }
            for (int n = 0; n < L->nodeCount; n++) L->nodeStart[n + 1] += L->nodeStart[n];
            for (int r = 0; r < src->rangeCount; r++)
                if (L->rangeNode[r] >= 0) L->nodeRanges[L->nodeStart[L->rangeNode[r]]++] = r;
            for (int n = L->nodeCount; n > 0; n--) L->nodeStart[n] = L->nodeStart[n - 1];
            L->nodeStart[0] = 0;
            L->cube = cube;
            cube = (R3D_MeshData){ 0 };
        }
    }
    R3D_FreeFaceGrid(&g);
    R3D_UnloadMeshData(cube);
    free(refs);
    free(node[0]);
    free(node[1]);
    if (!ok) {
        R3D_UnloadBoxLevels(L);
        return NULL;
    }
    int nodes[2] = { 0 }, meshes[2] = { 0 };
    long long faces[2] = { 0 }, turned[2] = { 0 };
    for (int i = 0; i < L->nodeCount; i++) nodes[L->nodes[i].level - 1]++;
    for (int i = 0; i < L->meshCount; i++) {
        const R3D_BoxLevelMesh *M = &L->meshes[i];
        int k = L->nodes[M->node].level - 1;
        if (M->count == 0) continue;
        meshes[k]++;
        for (int f = 0; f < 6; f++) faces[k] += M->n[f];
        turned[k] += M->n[6];
    }
    double mb[2], paint = 0.0;     // (a keyed level's instances carry 16 B more)
    for (int i = 0; i < L->meshCount; i++) if (Keyed(src, L->meshes[i].group)) paint = 16.0;
    for (int k = 0; k < 2; k++) mb[k] = L->mb[k] = (faces[k] * (24.0 + paint) + turned[k] * (40.0 + paint)) / 1048576.0;
    TraceLog(LOG_INFO, "R3D: Box mesh levels: level 1 %d nodes, %d meshes, %lld faces, %lld turned boxes, %.1f MB, "
             "%d boxes dropped; level 2 %d nodes, %d meshes, %lld faces, %lld turned boxes, %.1f MB, %d boxes dropped; %.0f ms",
             nodes[0], meshes[0], faces[0], turned[0], mb[0], L->dropped[0],
             nodes[1], meshes[1], faces[1], turned[1], mb[1], L->dropped[1], (GetTime() - t0) * 1000.0);
    return L;
}

R3D_LevelView R3D_GetLevelView(Camera3D camera, int renderHeight, float pixels)
{
    R3D_LevelView v = { .eye = camera.position, .ortho = camera.projection == CAMERA_ORTHOGRAPHIC };
    float view = v.ortho ? camera.fovy : 2.0f * tanf(camera.fovy * DEG2RAD * 0.5f);
    v.scale = pixels > 0.0f && view > 0.0f ? (float)renderHeight / (view * pixels) : 0.0f;
    return v;
}

float R3D_GetLevelDistance(const R3D_LevelView *view, BoundingBox bounds)
{
    return view->ortho ? 1.0f : Vector3Distance(view->eye, Vector3Clamp(view->eye, bounds.min, bounds.max));
}

bool R3D_SelectBoxLevels(R3D_BoxLevels *L, const R3D_LevelView *view, bool streamed)
{
    if (!L || L->nodeCount == 0) return false;
    bool lod = view->scale > 0.0f, pending = false;
    for (int n = 0; streamed && !pending && n < L->nodeCount; n++) pending = L->nodes[n].level == 1 && !L->nodes[n].ready;
    if (!lod && !pending) return false;
    for (int n = 0; n < L->nodeCount; n++) {            // (parents come first)
        R3D_BoxLevelNode *N = &L->nodes[n];
        float from = (N->level == 2 ? R3D_BOX_LEVEL_SIZE_2 : R3D_BOX_LEVEL_SIZE_1) * view->scale;
        float dist = R3D_GetLevelDistance(view, N->bounds);
        N->far = lod && dist >= (N->far ? R3D_BOX_LEVEL_HYSTERESIS * from : from);
        N->shown = (N->far || (N->level == 1 && streamed && !N->ready)) && (N->parent < 0 || !L->nodes[N->parent].shown);
    }
    return true;
}

bool R3D_IsRangeInLevel(const R3D_BoxLevels *L, int range)
{
    if (range >= L->rangeCount || L->rangeNode[range] < 0) return false;
    const R3D_BoxLevelNode *N = &L->nodes[L->rangeNode[range]];
    return N->shown || L->nodes[N->parent].shown;
}

// Whether the eye can be on the front side of a face looking dir of a box within b
static bool FaceCanShow(int dir, BoundingBox b, Vector3 eye)
{
    int axis = dir / 2;
    float v = axis == 0 ? eye.x : axis == 1 ? eye.y : eye.z;
    float lo = axis == 0 ? b.min.x : axis == 1 ? b.min.y : b.min.z, hi = axis == 0 ? b.max.x : axis == 1 ? b.max.y : b.max.z;
    return dir & 1 ? v < hi : v > lo;
}

// What the shown nodes draw of the level meshes order[from .. to), per level, cube face and
// material: each run of instances to fn (merged materials are opaque and cull back faces, so faces
// turned away from the eye are left out)
// cast: instead, what casts for level 0 that isn't resident (streaming): every face of the level 1
// meshes of the nodes that aren't ready. A run then ends with its level 2 node: a lamp draws every run it touches whole,
// and one over the whole map cost it every box there is
void R3D_ForBoxLevelRuns(const R3D_BoxLevels *L, const R3D_LevelView *view, int from, int to, bool cast, R3D_BoxLevelRunFn fn, void *ctx)
{
    // Where a top and a side meet (the edges of voxel steps), the two are at the same depth and the
    // later draw shows: tops first gives the merged meshes' picture best (their faces are box by box)
    static const int order[7] = { 4, 2, 3, 0, 1, 5, 6 };
    for (int level = 1; level <= (cast ? 1 : 2); level++)
        for (int k = 0; k < 7; k++) {
            int face = order[k];
            R3D_BoxLevelRun run = { 0 };
            int block = -1;             // (cast) the run's level 2 node
            for (int i = from; i < to; i++) {
                const R3D_BoxLevelMesh *M = &L->meshes[L->order[i]];
                const R3D_BoxLevelNode *N = &L->nodes[M->node];
                if (M->n[face] == 0 || N->level != level || (cast ? N->ready : !N->shown)) continue;
                if (!cast && face < 6 && !view->ortho && !FaceCanShow(L->faceDir[face], M->bounds, view->eye)) continue;
                if (run.count > 0 && run.group == M->group && run.at + run.count == M->at[face] && (!cast || block == N->parent)) {
                    run.count += M->n[face];
                    run.bounds.min = Vector3Min(run.bounds.min, M->bounds.min);
                    run.bounds.max = Vector3Max(run.bounds.max, M->bounds.max);
                    continue;
                }
                if (run.count > 0) fn(ctx, &run);
                run = (R3D_BoxLevelRun){ level, face, M->group, M->at[face], M->n[face], M->bounds };
                block = N->parent;
            }
            if (run.count > 0) fn(ctx, &run);
        }
}
