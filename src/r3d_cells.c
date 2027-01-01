/* r3d_cells.c -- R3D Cells
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_cells.h>
#include <math.h>
#include <stdlib.h>

#include "./common/r3d_work.h"

R3D_CellItem R3D_MakeCellItem(int group, int index, BoundingBox b, float cell)
{
    R3D_CellItem it = { .group = group, .index = index, .bounds = b };
    it.big = b.max.x - b.min.x > cell || b.max.z - b.min.z > cell;
    if (!it.big) {
        // (clamped as floats: a far-off box's cell fits no int)
        float cx = floorf((b.min.x + b.max.x) * 0.5f / cell), cz = floorf((b.min.z + b.max.z) * 0.5f / cell);
        it.cx = cx < -1e9f ? -1000000000 : cx > 1e9f ? 1000000000 : (int)cx;
        it.cz = cz < -1e9f ? -1000000000 : cz > 1e9f ? 1000000000 : (int)cz;
    }
    return it;
}

// By everything but the index, in squares of 1 << shift cells a side
static int CompareCells(const R3D_CellItem *a, const R3D_CellItem *b, int shift)
{
    if (a->group != b->group) return a->group < b->group ? -1 : 1;
    if (a->big != b->big) return a->big < b->big ? -1 : 1;
    if (a->turned != b->turned) return a->turned < b->turned ? -1 : 1;
    int ax = a->cx >> shift, bx = b->cx >> shift, az = a->cz >> shift, bz = b->cz >> shift;
    if (ax != bx) return ax < bx ? -1 : 1;
    if (az != bz) return az < bz ? -1 : 1;
    return 0;
}

static int CompareCellOrder(const void *pa, const void *pb, int shift)
{
    const R3D_CellItem *a = pa, *b = pb;
    int c = CompareCells(a, b, shift);
    return c ? c : a->index < b->index ? -1 : a->index > b->index;
}

int R3D_CompareCellItems(const void *pa, const void *pb) { return CompareCellOrder(pa, pb, 0); }
static int CompareCellSquares2(const void *pa, const void *pb) { return CompareCellOrder(pa, pb, 1); }
static int CompareCellSquares4(const void *pa, const void *pb) { return CompareCellOrder(pa, pb, 2); }

// Sorts items like qsort with cmp (one of the total orders below: no two items are equal), many of them on
// several threads: pieces sorted apart, then merged two by two
#define SORT_THREADED_MIN   32768
#define SORT_PIECES         16          // (a power of two)

typedef struct { R3D_CellItem *from, *to; int count, width;    // width: of a sorted run, in pieces
                 int (*cmp)(const void *, const void *); } SortJob;

static int SortAt(const SortJob *J, int piece)
{
    return (int)((long long)J->count * piece / SORT_PIECES);
}

static void SortWork(void *ctx, int i)
{
    SortJob *J = ctx;
    qsort(J->from + SortAt(J, i), (size_t)(SortAt(J, i + 1) - SortAt(J, i)), sizeof(R3D_CellItem), J->cmp);
}

static void MergeWork(void *ctx, int i)
{
    SortJob *J = ctx;
    int a = SortAt(J, 2 * i * J->width), mid = SortAt(J, (2 * i + 1) * J->width), end = SortAt(J, (2 * i + 2) * J->width);
    for (int b = mid, k = a; k < end; k++)
        J->to[k] = a < mid && (b >= end || J->cmp(&J->from[a], &J->from[b]) < 0) ? J->from[a++] : J->from[b++];
}

static void SortItems(R3D_CellItem *items, int n, int (*cmp)(const void *, const void *))
{
    R3D_CellItem *tmp = n >= SORT_THREADED_MIN ? malloc(sizeof(R3D_CellItem) * (size_t)n) : NULL;
    if (!tmp) {
        qsort(items, (size_t)n, sizeof(R3D_CellItem), cmp);
        return;
    }
    SortJob J = { .from = items, .to = tmp, .count = n, .width = 1, .cmp = cmp };
    r3d_work_run(SORT_PIECES, 1, SortWork, &J);
    for (; J.width < SORT_PIECES; J.width *= 2) {       // (four rounds: the result is in items again)
        r3d_work_run(SORT_PIECES / (2 * J.width), 1, MergeWork, &J);
        R3D_CellItem *s = J.from;
        J.from = J.to;
        J.to = s;
    }
    free(tmp);
}

// Sparse cells drawn as one: where the items of one kind (group, turned) in a square of 4 x 4 cells
// (a level 1 node) or else 2 x 2 are at most CELL_JOIN, they all get the square's first cell. A draw
// call costs more than the few boxes that culling by the smaller cells would save. `items` come out
// sorted by R3D_CompareCellItems
#define CELL_JOIN           1024

void R3D_SortCellItems(R3D_CellItem *items, int n)
{
    static int (*const compare[3])(const void *, const void *) = { R3D_CompareCellItems, CompareCellSquares2, CompareCellSquares4 };
    for (int shift = 2; shift > 0; shift--) {
        SortItems(items, n, compare[shift]);
        for (int k = 0, end; k < n; k = end) {
            const R3D_CellItem *a = &items[k];
            for (end = k + 1; end < n && CompareCells(a, &items[end], shift) == 0;) end++;
            if (a->big || end - k > CELL_JOIN) continue;
            int x = (a->cx >> shift) * (1 << shift), z = (a->cz >> shift) * (1 << shift);
            for (int j = k; j < end; j++) {
                items[j].cx = x;
                items[j].cz = z;
            }
        }
    }
    SortItems(items, n, compare[0]);
}
