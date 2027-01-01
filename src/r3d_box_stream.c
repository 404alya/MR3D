/* r3d_box_stream.c -- R3D Box Mesh Streaming
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_box_stream.h>
#include <r3d/r3d_vertex.h>
#include <raymath.h>
#include <math.h>
#include <stdlib.h>

#define STREAM_MS           1.0         // build time of a frame (at least one mesh)
#define STREAM_LOAD         1.25f
#define STREAM_RELEASE      1.5f

double R3D_GetMeshBytes(const R3D_Mesh *m)
{
    return (double)m->vertexCount * sizeof(R3D_Vertex) + 4.0 * m->indexCount;
}

static bool Missing(const R3D_BoxLevels *L, const R3D_DrawRange *ranges, int r)
{
    return ranges[r].streamed && L->l0[r].vertexCount == 0;
}

static bool NodeReady(const R3D_BoxLevels *L, const R3D_DrawRange *ranges, int n)
{
    for (int k = L->nodeStart[n]; k < L->nodeStart[n + 1]; k++)
        if (Missing(L, ranges, L->nodeRanges[k])) return false;
    return true;
}

void R3D_MarkBoxStream(R3D_BoxLevels *L, const R3D_DrawRange *ranges)
{
    for (int n = 0; n < L->nodeCount; n++)
        if (L->nodes[n].level == 1) L->nodes[n].ready = NodeReady(L, ranges, n);
}

typedef struct { float dist, key; int node; } StreamNode;

static int CompareStreamNodes(const void *pa, const void *pb)
{
    const StreamNode *a = pa, *b = pb;
    if (a->key != b->key) return a->key < b->key ? -1 : 1;
    return a->node - b->node;
}

R3D_BoxStreamResult R3D_UpdateBoxStream(R3D_BoxLevels *L, const R3D_DrawRange *ranges, const R3D_BoxStreamView *v, const R3D_BoxStreamCalls *calls)
{
    R3D_BoxStreamResult st = { 0 };
    bool settle = v->settle || !v->on;          // (off: everything, now)
    float level1 = v->view.scale > 0.0f ? R3D_BOX_LEVEL_SIZE_1 * v->view.scale : INFINITY;
    float load = v->on ? fmaxf(STREAM_LOAD * level1, v->range) : INFINITY;
    float release = fmaxf(STREAM_RELEASE * level1, 1.2f * load);
    StreamNode *nodes = malloc(sizeof(StreamNode) * (L->nodeCount > 0 ? (size_t)L->nodeCount : 1));
    int count = 0;
    for (int n = 0; nodes && n < L->nodeCount; n++) {
        const R3D_BoxLevelNode *N = &L->nodes[n];
        if (N->level != 1) continue;
        float dist = v->view.ortho ? 0.0f : Vector3Distance(v->view.eye, Vector3Clamp(v->view.eye, N->bounds.min, N->bounds.max));
        Vector3 to = Vector3Subtract(Vector3Scale(Vector3Add(N->bounds.min, N->bounds.max), 0.5f), v->view.eye);
        // (nearest first, what is ahead before what is behind)
        nodes[count++] = (StreamNode){ dist, dist * (Vector3DotProduct(to, v->forward) > 0.0f ? 1.0f : 1.5f), n };
    }
    if (count > 0) qsort(nodes, (size_t)count, sizeof(StreamNode), CompareStreamNodes);
    double budget = v->on && v->budget > 0.0 && !v->keep ? v->budget : INFINITY, used = 0.0;
    double t0 = GetTime();
    for (int i = 0; i < count; i++) {
        int n = nodes[i].node;
        R3D_BoxLevelNode *N = &L->nodes[n];
        float dist = nodes[i].dist;
        double bytes = 0.0;
        bool resident = false;
        for (int k = L->nodeStart[n]; k < L->nodeStart[n + 1]; k++) {
            const R3D_DrawRange *R = &ranges[L->nodeRanges[k]];
            if (R->streamed) bytes += R->tris * (2.0 * sizeof(R3D_Vertex) + 12.0);
            resident |= L->l0[L->nodeRanges[k]].vertexCount > 0;
        }
        bool wanted = dist < load || (resident && dist < release);
        if (wanted && used + bytes > budget) {
            wanted = false;
            st.overBudget |= dist < level1;
        }
        if (!wanted && v->keep) continue;
        if (!wanted) {
            for (int k = L->nodeStart[n]; k < L->nodeStart[n + 1]; k++) {
                R3D_Mesh *m = &L->l0[L->nodeRanges[k]];
                if (m->vertexCapacity <= 0) continue;
                calls->release(calls->ctx, m);
                *m = (R3D_Mesh){ 0 };
                st.released++;
            }
            N->ready = NodeReady(L, ranges, n);
            continue;
        }
        used += bytes;
        if (N->ready) continue;
        for (int k = L->nodeStart[n]; k < L->nodeStart[n + 1]; k++) {
            int r = L->nodeRanges[k];
            if (!Missing(L, ranges, r)) continue;
            if (!settle && dist >= v->now && st.built > 0 && (GetTime() - t0) * 1000.0 >= STREAM_MS) {
                st.pending++;
                continue;
            }
            // (out of memory: the range stays missing, so level 1 stays; tried again next frame)
            if (calls->build(calls->ctx, r, &L->l0[r])) st.built++;
            else st.failed = true;
        }
        N->ready = NodeReady(L, ranges, n);
        if (N->ready) calls->ready(calls->ctx, N->bounds);
    }
    free(nodes);
    st.ms = (GetTime() - t0) * 1000.0;
    return st;
}
