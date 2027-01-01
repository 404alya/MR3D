/* r3d_box_faces.c -- R3D Box Faces
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_box_faces.h>
#include <r3d/r3d_mesh_data.h>
#include <raymath.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "./common/r3d_box_list.h"

#ifdef _WIN32
#   define NOGDI
#   define NOUSER
#   define WIN32_LEAN_AND_MEAN
#   include <windows.h>
#   undef near
#   undef far
#endif

#ifdef R3D_NO_C11_THREADS
#   include <tinycthread.h>
#else
#   include <threads.h>
#endif

// --- Hidden box faces
// A face of box i is hidden when its rectangle lies inside the union of the rectangles (on its
// plane) of the occluders: opaque boxes B != i that occupy the space right outside it (a face
// toward +a at plane p: B.min[a] <= p < B.max[a]; toward -a: B.min[a] < p <= B.max[a]). Exact
// float compares, no epsilon (touching boxes come from identical arithmetic), and a face stays
// whenever it isn't proven covered. The occluders are looked up in a grid of HIDE_CELL cells
// (a hash of the occupied cells); boxes in too many cells are tested against every face.
#define HIDE_CELL           4.0f
#define HIDE_CELLS_MAX      1024        // a box in more cells goes to the "big" list; a face over more cells stays
#define HIDE_PIECES         64          // a face the occluders leave in more pieces stays
// An occluder must reach this far (m) beyond the face's plane. 0: every covered face goes (25 % of
// maps/monolith's box triangles), but a face lying only a few cm behind its covering surface shows
// through the 24-bit depth buffer at some pixels past ~30 m (z-fighting), so the image changes
// there (0.03 % of the pixels). 0.25 keeps such faces: 9 % of the triangles go, and the image of
// maps/monolith stays the same within its render noise (0.05: 13 %, a few pixels differ)
#define HIDE_MIN_COVER      0.0f

typedef struct { float x0, y0, x1, y1; } Rect;                  // on the two axes other than the face's

static int HideCell(float v)
{
    float c = floorf(v / HIDE_CELL);
    return c < -1e9f ? -1000000000 : c > 1e9f ? 1000000000 : (int)c;
}

// Cell range of a box; false when it covers more than HIDE_CELLS_MAX cells
static bool HideCells(const R3D_FaceGridBox *b, int lo[3], int hi[3])
{
    double n = 1.0;
    for (int a = 0; a < 3; a++) {
        lo[a] = HideCell(b->mn[a]);
        hi[a] = HideCell(b->mx[a]);
        n *= (double)hi[a] - lo[a] + 1.0;
    }
    return n <= HIDE_CELLS_MAX;
}

static unsigned long long HideKey(const int cell[3])
{
    unsigned long long k = 0;
    for (int a = 0; a < 3; a++) {
        long long c = (long long)cell[a] + (1 << 20);           // (clamped: far cells share a key, the exact test follows)
        k = k << 21 | (unsigned long long)(c < 0 ? 0 : c > 0x1FFFFF ? 0x1FFFFF : c);
    }
    return k;
}

// Does B occupy the space right outside the face (axis a, plane p, toward dir) and overlap its rect?
static inline bool Covers(const R3D_FaceGridBox *B, int a, int dir, float p, int u, int v, const Rect *face)
{
    return (dir > 0 ? B->mn[a] <= p && p + HIDE_MIN_COVER < B->mx[a] : B->mn[a] + HIDE_MIN_COVER < p && p <= B->mx[a]) &&
           B->mn[u] < face->x1 && B->mx[u] > face->x0 && B->mn[v] < face->y1 && B->mx[v] > face->y0;
}

// Takes B's rectangle out of the pieces; false when that leaves too many pieces
static bool CoverPieces(Rect *piece, int *n, const R3D_FaceGridBox *B, int u, int v)
{
    for (int k = 0; k < *n; ) {
        Rect P = piece[k];
        float x0 = P.x0 > B->mn[u] ? P.x0 : B->mn[u], y0 = P.y0 > B->mn[v] ? P.y0 : B->mn[v];
        float x1 = P.x1 < B->mx[u] ? P.x1 : B->mx[u], y1 = P.y1 < B->mx[v] ? P.y1 : B->mx[v];
        if (x0 >= x1 || y0 >= y1) { k++; continue; }
        if (*n + 3 >= HIDE_PIECES) return false;
        piece[k] = piece[--*n];                                 // P is replaced by what B leaves of it
        if (P.x0 < x0) piece[(*n)++] = (Rect){ P.x0, P.y0, x0, P.y1 };
        if (x1 < P.x1) piece[(*n)++] = (Rect){ x1, P.y0, P.x1, P.y1 };
        if (P.y0 < y0) piece[(*n)++] = (Rect){ x0, P.y0, x1, y0 };
        if (y1 < P.y1) piece[(*n)++] = (Rect){ x0, y1, x1, P.y1 };
    }
    return true;
}

// nb: the boxes that touch or overlap box i (the only ones that can cover its faces)
static bool FaceHidden(const R3D_FaceGridBox *bx, const int *nb, int nbCount, int i, int a, int dir, Rect *piece)
{
    const R3D_FaceGridBox *A = &bx[i];
    int u = a == 0 ? 1 : 0, v = a == 2 ? 1 : 2;
    float p = dir > 0 ? A->mx[a] : A->mn[a];
    Rect face = { A->mn[u], A->mn[v], A->mx[u], A->mx[v] };
    if (face.x0 >= face.x1 || face.y0 >= face.y1) return true;     // no area: nothing to see
    int n = 1;
    piece[0] = face;
    for (int k = 0; k < nbCount; k++) {
        if (!Covers(&bx[nb[k]], a, dir, p, u, v, &face)) continue;
        if (!CoverPieces(piece, &n, &bx[nb[k]], u, v)) return false;
        if (n == 0) return true;
    }
    return false;
}

// The occluder grid: per occupied cell (open-addressed hash of HideKey), its occluders in
// ascending box order (as sorted entries were), so neighbours come in the same order as before

typedef struct {
    const R3D_BoxList *d;
    const R3D_FaceGridBox *bx;
    const int *big;
    int bigCount;
    const R3D_FaceGridSlot *slots;
    unsigned int slotMask;
    const int *ids;                     // the cells' occluders, slot by slot
    const R3D_FaceGridBox *gbox;                   // their boxes, in the same order
    int axis[6], dir[6];
    unsigned char *hidden;
    // Levels (level > 0): only the boxes level keeps, hidden by the ones it keeps in the same node
    // (or kept at every level). pin: no hidden faces are written, the occluders of the hidden0 faces
    // in another node are marked instead. node: per box its node, -1 in none
    int level;
    const unsigned char *keep, *hidden0;
    const int *node;
    atomic_uchar *pin;
    atomic_int next;                    // first box of the next chunk to take
} HideJob;

static unsigned int HideHash(unsigned long long key, unsigned int mask)
{
    return (unsigned int)((key * 0x9E3779B97F4A7C15ull) >> 32) & mask;
}

static const R3D_FaceGridSlot *HideFind(const HideJob *J, unsigned long long key)
{
    for (unsigned int h = HideHash(key, J->slotMask); ; h = (h + 1) & J->slotMask) {
        const R3D_FaceGridSlot *S = &J->slots[h];
        if (S->count == 0 || S->key == key) return S->count ? S : NULL;
    }
}

// The faces of boxes [from, to) (scratch: nb and stamp per box, piece HIDE_PIECES)
static void HideRange(HideJob *J, int from, int to, int *nb, int *stamp, Rect *piece)
{
    const R3D_BoxList *d = J->d;
    for (int i = from; i < to; i++) {
        int m = MaterialOf(d, i), nbCount = 0, lo[3], hi[3], cell[3];
        if (m < 0 || !Merges(d, m) || TurnedOf(d, i)) continue;   // (a turned box shows every face)
        if (J->level > 0 && (J->keep[i] < J->level || J->node[i] < 0)) continue;
        if (J->pin && (!J->hidden0[i] || LeftOut(d, i))) continue;
        const R3D_FaceGridBox *A = &J->bx[i];
        // Neighbours: the occluders in A's cells (a touching box shares a cell with A), once
        // each, and the big ones. A box in too many cells only has the big ones.
        if (HideCells(A, lo, hi)) {
            for (cell[0] = lo[0]; cell[0] <= hi[0]; cell[0]++)
                for (cell[1] = lo[1]; cell[1] <= hi[1]; cell[1]++)
                    for (cell[2] = lo[2]; cell[2] <= hi[2]; cell[2]++) {
                        const R3D_FaceGridSlot *S = HideFind(J, HideKey(cell));
                        for (int e = S ? S->first : 0, end = S ? S->first + S->count : 0; e < end; e++) {
                            const R3D_FaceGridBox *B = &J->gbox[e];
                            if (!((B->mn[0] <= A->mx[0]) & (B->mx[0] >= A->mn[0]) & (B->mn[1] <= A->mx[1]) &
                                  (B->mx[1] >= A->mn[1]) & (B->mn[2] <= A->mx[2]) & (B->mx[2] >= A->mn[2]))) continue;
                            int id = J->ids[e];
                            if (id == i || stamp[id] == i) continue;
                            stamp[id] = i;
                            nb[nbCount++] = id;
                        }
                    }
        }
        for (int k = 0; k < J->bigCount; k++) {
            const R3D_FaceGridBox *B = &J->bx[J->big[k]];
            if (J->big[k] == i || B->mn[0] > A->mx[0] || B->mx[0] < A->mn[0] || B->mn[1] > A->mx[1] || B->mx[1] < A->mn[1] ||
                B->mn[2] > A->mx[2] || B->mx[2] < A->mn[2]) continue;
            nb[nbCount++] = J->big[k];
        }
        if (J->pin) {
            for (int k = 0; k < nbCount; k++) {
                if (J->node[i] >= 0 && J->node[nb[k]] == J->node[i]) continue;
                for (int f = 0; f < 6; f++) {
                    if (!(J->hidden0[i] >> f & 1)) continue;
                    int a = J->axis[f], u = a == 0 ? 1 : 0, v = a == 2 ? 1 : 2;
                    float at = J->dir[f] > 0 ? A->mx[a] : A->mn[a];
                    Rect face = { A->mn[u], A->mn[v], A->mx[u], A->mx[v] };
                    if (Covers(&J->bx[nb[k]], a, J->dir[f], at, u, v, &face))
                        atomic_store_explicit(&J->pin[nb[k]], 1, memory_order_relaxed);
                }
            }
            continue;
        }
        if (J->level > 0) {
            int n = 0;
            for (int k = 0; k < nbCount; k++)
                if (J->keep[nb[k]] == 2 || (J->keep[nb[k]] >= J->level && J->node[nb[k]] == J->node[i])) nb[n++] = nb[k];
            nbCount = n;
        }
        for (int f = 0; f < 6; f++)
            if (FaceHidden(J->bx, nb, nbCount, i, J->axis[f], J->dir[f], piece)) J->hidden[i] |= (unsigned char)(1u << f);
    }
}

#define HIDE_CHUNK          512         // boxes a thread takes at a time
#define HIDE_THREADS        8           // at most (with the calling thread)

// A worker: chunks of boxes until none are left (out of memory: it takes none)
static void HideWork(HideJob *J)
{
    int count = J->d->count;
    int *nb = malloc(sizeof(int) * (size_t)count), *stamp = malloc(sizeof(int) * (size_t)count);
    Rect *piece = malloc(sizeof(Rect) * HIDE_PIECES);
    bool ok = nb && stamp && piece;
    for (int i = 0; ok && i < count; i++) stamp[i] = -1;
    for (int from; ok && (from = atomic_fetch_add(&J->next, HIDE_CHUNK)) < count; )
        HideRange(J, from, from + HIDE_CHUNK < count ? from + HIDE_CHUNK : count, nb, stamp, piece);
    free(piece);
    free(stamp);
    free(nb);
}

static int HideThread(void *job)
{
    HideWork(job);
    return 0;
}


void R3D_FreeFaceGrid(R3D_FaceGrid *g)
{
    free(g->gbox);
    free(g->ids);
    free(g->slots);
    free(g->big);
    free(g->bx);
    memset(g, 0, sizeof(*g));
}

bool R3D_BuildFaceGrid(const R3D_BoxList *d, const unsigned char *skip, R3D_FaceGrid *g)
{
    memset(g, 0, sizeof(*g));
    int count = d->count;
    size_t cap = count > 0 ? (size_t)count : 1;
    g->bx = malloc(sizeof(R3D_FaceGridBox) * cap);
    g->big = malloc(sizeof(int) * cap);
    bool ok = g->bx && g->big;
    long long total = 0;
    for (int i = 0; i < count && ok; i++) {
        const BoundingBox *B = &d->bounds[i];
        g->bx[i] = (R3D_FaceGridBox){ { B->min.x, B->min.y, B->min.z }, { B->max.x, B->max.y, B->max.z } };
        int m = MaterialOf(d, i), lo[3], hi[3];
        // (a turned box hides nothing: its AABB is not its shape)
        if (m < 0 || !Occludes(d, m) || (skip && skip[i]) || TurnedOf(d, i) ||
            (d->absent && d->absent[i]))
            continue;
        if (!HideCells(&g->bx[i], lo, hi)) g->big[g->bigCount++] = i;
        else total += (long long)(hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1);
    }
    if (ok && total <= R3D_FACE_GRID_MAX) {
        // Two passes over the occluders' cells: count per cell, then place each box after the
        // cell's earlier ones (ascending box order within a cell)
        unsigned int nslots = 2;
        while (nslots < 2 * (unsigned long long)total) nslots <<= 1;
        g->slotMask = nslots - 1;
        g->slots = calloc(nslots, sizeof(R3D_FaceGridSlot));
        g->ids = malloc(sizeof(int) * (total > 0 ? (size_t)total : 1));
        g->gbox = malloc(sizeof(R3D_FaceGridBox) * (total > 0 ? (size_t)total : 1));
        ok = g->slots && g->ids && g->gbox;
        R3D_FaceGridSlot *slots = g->slots;
        for (int pass = 0; pass < 2 && ok; pass++) {
            for (unsigned int h = 0, at = 0; pass == 1 && h < nslots; h++) {
                slots[h].first = (int)at;           // (advanced while filling, set back below)
                at += (unsigned int)slots[h].count;
            }
            for (int i = 0; i < count; i++) {
                int m = MaterialOf(d, i), lo[3], hi[3], cell[3];
                if (m < 0 || !Occludes(d, m) || (skip && skip[i]) || TurnedOf(d, i) ||
                    (d->absent && d->absent[i]) || !HideCells(&g->bx[i], lo, hi))
                    continue;
                for (cell[0] = lo[0]; cell[0] <= hi[0]; cell[0]++)
                    for (cell[1] = lo[1]; cell[1] <= hi[1]; cell[1]++)
                        for (cell[2] = lo[2]; cell[2] <= hi[2]; cell[2]++) {
                            unsigned long long key = HideKey(cell);
                            unsigned int h = HideHash(key, g->slotMask);
                            while (slots[h].count && slots[h].key != key) h = (h + 1) & g->slotMask;
                            if (pass == 0) {
                                slots[h].key = key;
                                slots[h].count++;
                            } else {
                                int e = slots[h].first++;
                                g->ids[e] = i;
                                g->gbox[e] = g->bx[i];
                            }
                        }
            }
        }
        for (unsigned int h = 0; ok && h < nslots; h++) slots[h].first -= slots[h].count;
    }
    if (!ok) R3D_FreeFaceGrid(g);
    return ok;
}

// The job over grid g: the face axes and directions from R3D's cube (its face order)
static void HideJobInit(HideJob *J, const R3D_BoxList *d, const R3D_FaceGrid *g, const R3D_MeshData *cube, unsigned char *hidden)
{
    memset(J, 0, sizeof(*J));
    J->d = d;
    J->bx = g->bx;
    J->big = g->big;
    J->bigCount = g->bigCount;
    J->slots = g->slots;
    J->slotMask = g->slotMask;
    J->ids = g->ids;
    J->gbox = g->gbox;
    J->hidden = hidden;
    atomic_init(&J->next, 0);
    for (int f = 0; f < 6; f++) {
        Vector3 nrm = R3D_UnpackNormal(cube->vertices[f * 4].normal);
        J->axis[f] = fabsf(nrm.x) > 0.5f ? 0 : fabsf(nrm.y) > 0.5f ? 1 : 2;
        J->dir[f] = (J->axis[f] == 0 ? nrm.x : J->axis[f] == 1 ? nrm.y : nrm.z) > 0.0f ? 1 : -1;
    }
}

// J over every box, on up to HIDE_THREADS threads. Done when every chunk was taken: a worker does
// each chunk it takes, and one that is out of memory takes none
static bool HideRun(HideJob *J)
{
    int count = J->d->count;
    atomic_store(&J->next, 0);
    thrd_t thread[HIDE_THREADS - 1];
    int threads = 0;
    while (threads < HIDE_THREADS - 1 && count > (threads + 1) * HIDE_CHUNK &&
           thrd_create(&thread[threads], HideThread, J) == thrd_success) threads++;
    HideWork(J);
    for (int t = 0; t < threads; t++) thrd_join(thread[t], NULL);
    return atomic_load(&J->next) >= count;
}

bool R3D_FindHiddenFaces(const R3D_BoxList *d, const R3D_FaceGrid *g, const R3D_MeshData *cube, unsigned char *hidden)
{
    if (!g->slots) return true;
    HideJob J;
    HideJobInit(&J, d, g, cube, hidden);
    return HideRun(&J);
}

bool R3D_FindHiddenFacesOf(const R3D_BoxList *d, const R3D_FaceGrid *g, const R3D_MeshData *cube, const int *boxes, int count,
                           unsigned char *hidden)
{
    if (!g->slots) return true;
    HideJob J;
    HideJobInit(&J, d, g, cube, hidden);
    int *nb = malloc(sizeof(int) * (size_t)d->count), *stamp = malloc(sizeof(int) * (size_t)d->count);
    Rect *piece = malloc(sizeof(Rect) * HIDE_PIECES);
    bool ok = nb && stamp && piece;
    for (int i = 0; ok && i < d->count; i++) stamp[i] = -1;
    for (int k = 0; ok && k < count; k++) {
        hidden[boxes[k]] = 0;
        HideRange(&J, boxes[k], boxes[k] + 1, nb, stamp, piece);
    }
    free(nb);
    free(stamp);
    free(piece);
    return ok;
}

bool R3D_KeepNodeOccluders(const R3D_BoxList *d, const R3D_FaceGrid *g, const R3D_MeshData *cube, const unsigned char *hidden,
                           const int *node, unsigned char *keep)
{
    if (!g->slots) return true;
    atomic_uchar *pin = calloc(d->count > 0 ? (size_t)d->count : 1, sizeof(atomic_uchar));
    if (!pin) return false;
    HideJob J;
    HideJobInit(&J, d, g, cube, NULL);
    J.pin = pin;
    J.hidden0 = hidden;
    J.node = node;
    bool ok = HideRun(&J);
    for (int b = 0; b < d->count; b++) if (atomic_load(&pin[b])) keep[b] = 2;
    free(pin);
    return ok;
}

bool R3D_FindLevelHiddenFaces(const R3D_BoxList *d, const R3D_FaceGrid *g, const R3D_MeshData *cube, int level,
                              const unsigned char *keep, const int *node, unsigned char *hidden)
{
    if (!g->slots) return true;
    HideJob J;
    HideJobInit(&J, d, g, cube, hidden);
    J.level = level;
    J.keep = keep;
    J.node = node;
    return HideRun(&J);
}

long long R3D_CountFaceGridEntries(const R3D_BoxList *d)
{
    long long total = 0;
    for (int b = 0; b < d->count; b++) {
        int m = MaterialOf(d, b), lo[3], hi[3];
        if (m < 0 || !Occludes(d, m) || TurnedOf(d, b) || (d->absent && d->absent[b])) continue;
        R3D_FaceGridBox bx = { { d->bounds[b].min.x, d->bounds[b].min.y, d->bounds[b].min.z },
                               { d->bounds[b].max.x, d->bounds[b].max.y, d->bounds[b].max.z } };
        if (HideCells(&bx, lo, hi)) total += (long long)(hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1);
    }
    return total;
}

typedef struct { int box, next; } LodEntry;

typedef struct { unsigned long long key; int head; } LodCell;   // head: its last entry, -1 free

static int LodRoot(int *up, int i)
{
    while (up[i] != i) i = up[i] = up[up[i]];
    return i;
}

// The cells of box B grown by margin
static void LodCells(const BoundingBox *B, float cell, float margin, int lo[3], int hi[3])
{
    const float mn[3] = { B->min.x, B->min.y, B->min.z }, mx[3] = { B->max.x, B->max.y, B->max.z };
    for (int a = 0; a < 3; a++) {
        lo[a] = (int)floorf(Clamp((mn[a] - margin) / cell, -1e9f, 1e9f));
        hi[a] = (int)floorf(Clamp((mx[a] + margin) / cell, -1e9f, 1e9f));
    }
}

// A box under a level's size may be a part of something bigger (a wall of small voxels): the boxes
// under size that touch each other, or leave gaps under a quarter of it (under a quarter pixel
// where the level is drawn), count as one thing by their union's second largest extent. Raises
// keep to level for the boxes of a thing that reaches size. False when out of memory
bool R3D_KeepBoxClusters(const R3D_BoxList *d, unsigned char *keep, int level, float size)
{
    float cell = fmaxf(4.0f * size, 1.0f), gap = 0.25f * size;
    int count = d->count, lo[3], hi[3], c[3];
    long long total = 0;
    for (int i = 0; i < count && total <= R3D_FACE_GRID_MAX; i++) {
        if (keep[i] >= level) continue;
        LodCells(&d->bounds[i], cell, 0.5f * gap, lo, hi);
        total += (long long)(hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1);
    }
    if (total == 0) return true;
    if (total > R3D_FACE_GRID_MAX) {                             // too many to tell: kept
        for (int i = 0; i < count; i++) if (keep[i] < level) keep[i] = (unsigned char)level;
        return true;
    }
    unsigned int slots = 2;
    while (slots < 2 * (unsigned long long)total) slots <<= 1;
    LodCell *table = malloc(sizeof(LodCell) * slots);
    LodEntry *entries = malloc(sizeof(LodEntry) * (size_t)total);
    int *up = malloc(sizeof(int) * (size_t)count);
    BoundingBox *whole = malloc(sizeof(BoundingBox) * (size_t)count);
    unsigned char *joined = calloc((size_t)count, 1);
    bool ok = table && entries && up && whole && joined;
    for (unsigned int h = 0; ok && h < slots; h++) table[h].head = -1;
    int n = 0;
    for (int i = 0; ok && i < count; i++) {
        if (keep[i] >= level) continue;
        const BoundingBox *A = &d->bounds[i];
        up[i] = i;
        whole[i] = *A;
        LodCells(A, cell, 0.5f * gap, lo, hi);
        for (c[0] = lo[0]; c[0] <= hi[0]; c[0]++)
            for (c[1] = lo[1]; c[1] <= hi[1]; c[1]++)
                for (c[2] = lo[2]; c[2] <= hi[2]; c[2]++) {
                    unsigned long long key = HideKey(c);
                    unsigned int h = HideHash(key, slots - 1);
                    while (table[h].head >= 0 && table[h].key != key) h = (h + 1) & (slots - 1);
                    for (int e = table[h].head; e >= 0; e = entries[e].next) {
                        int other = LodRoot(up, entries[e].box), mine = LodRoot(up, i);
                        if (other == mine) continue;
                        const BoundingBox *B = &d->bounds[entries[e].box];
                        if (A->min.x - gap <= B->max.x && A->max.x + gap >= B->min.x && A->min.y - gap <= B->max.y &&
                            A->max.y + gap >= B->min.y && A->min.z - gap <= B->max.z && A->max.z + gap >= B->min.z)
                            up[other] = mine;
                    }
                    table[h].key = key;
                    entries[n] = (LodEntry){ i, table[h].head };
                    table[h].head = n++;
                }
    }
    for (int i = 0; ok && i < count; i++) {
        if (keep[i] >= level) continue;
        int r = LodRoot(up, i);
        if (r == i) continue;
        joined[r] = 1;
        whole[r].min = Vector3Min(whole[r].min, d->bounds[i].min);
        whole[r].max = Vector3Max(whole[r].max, d->bounds[i].max);
    }
    for (int i = 0; ok && i < count; i++) {
        if (keep[i] >= level) continue;
        int r = LodRoot(up, i);             // (a box on its own goes by its own size, turned or not)
        if (joined[r] && SecondExtent(Vector3Subtract(whole[r].max, whole[r].min)) >= size) keep[i] = (unsigned char)level;
    }
    free(joined);
    free(whole);
    free(up);
    free(entries);
    free(table);
    return ok;
}
