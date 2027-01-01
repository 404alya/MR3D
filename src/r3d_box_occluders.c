/* r3d_box_occluders.c -- R3D Box Occluders
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_box_occluders.h>
#include <r3d/r3d_mesh_data.h>
#include <r3d/r3d_vertex.h>
#include <raymath.h>
#include <rlgl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "./common/r3d_box_list.h"

#define OCCLUSION_WIDTH     256         // the buffer over the whole picture
#define OCCLUSION_HEIGHT    128
#define OCCLUSION_MIN_AREA  1.0f        // m2 of an occluder's largest side
#define OCCLUSION_MIN_COVER 48.0        // pixels of the buffer an occluder has to cover, roughly

#define OCCLUSION_PAYS      200         // draws a frame has to hide, and one more for every 8 asked about, to be worth it
#define OCCLUSION_PAUSE     15          // frames drawn without the test after one that wasn't
#define OCCLUSION_BLOCK     64          // neighbouring boxes looked at, or passed over, together

#define OCCLUSION_TURNS     8           // the candidates are looked through in as many frames, unless the view jumps

typedef struct { int cell[3], box; } OccluderKey;

static int OccluderCell(float twice)
{
    float c = floorf(twice / 32.0f);
    return c < -1e6f ? -1000000 : c > 1e6f ? 1000000 : (int)c;
}

static int CompareOccluderKeys(const void *a, const void *b)
{
    const OccluderKey *x = a, *y = b;
    for (int k = 0; k < 3; k++)
        if (x->cell[k] != y->cell[k]) return x->cell[k] < y->cell[k] ? -1 : 1;
    return (x->box > y->box) - (x->box < y->box);
}

void R3D_FreeBoxOccluders(R3D_BoxOccluders *O)
{
    R3D_FreeOcclusion(&O->buffer);
    free(O->boxes);
    free(O->blocks);
    *O = (R3D_BoxOccluders){ 0 };
}

bool R3D_SetBoxOccluders(R3D_BoxOccluders *O, const R3D_BoxList *d, const unsigned char *solid)
{
    O->on = false;
    O->pickCount = 0;
    R3D_MeshData cube = R3D_GenMeshDataCube(1.0f, 1.0f, 1.0f);
    bool ok = cube.vertexCount == 24;
    for (int f = 0; ok && f < 6; f++) O->faceBit[f] = FaceOfNormal(R3D_UnpackNormal(cube.vertices[4 * f].normal));
    R3D_UnloadMeshData(cube);

    // The occluders, sorted by 16 m cells, in blocks
    OccluderKey *keys = NULL;
    int count = 0, cap = 0;
    for (int b = 0; ok && b < d->count; b++) {
        int m = MaterialOf(d, b);
        if (m < 0 || !solid[m] || TurnedOf(d, b)) continue;
        // (a level leaves out no box this large: R3D_BOX_LEVEL_SIZE_2)
        BoundingBox x = d->bounds[b];
        Vector3 s = Vector3Subtract(x.max, x.min);
        float largest = fmaxf(s.x, fmaxf(s.y, s.z)), second = SecondExtent(s);
        if (second < R3D_BOX_LEVEL_SIZE_2 || largest * second < OCCLUSION_MIN_AREA) continue;
        if (count == cap) {
            cap = cap > 0 ? 2 * cap : 64;
            OccluderKey *more = realloc(keys, sizeof(OccluderKey) * (size_t)cap);
            if (!(ok = more != NULL)) break;
            keys = more;
        }
        keys[count++] = (OccluderKey){ { OccluderCell(x.min.x + x.max.x), OccluderCell(x.min.z + x.max.z), OccluderCell(x.min.y + x.max.y) }, b };
    }
    if (count > 0) qsort(keys, (size_t)count, sizeof(OccluderKey), CompareOccluderKeys);
    free(O->boxes);
    free(O->blocks);
    O->boxCount = count;
    O->blockCount = (count + OCCLUSION_BLOCK - 1) / OCCLUSION_BLOCK;
    O->boxes = malloc(sizeof(R3D_OccluderBox) * (count > 0 ? (size_t)count : 1));
    O->blocks = calloc(O->blockCount > 0 ? (size_t)O->blockCount : 1, sizeof(R3D_OccluderBlock));
    ok = ok && O->boxes && O->blocks;
    for (int i = 0; ok && i < count; i++) {
        R3D_OccluderBlock *B = &O->blocks[i / OCCLUSION_BLOCK];
        BoundingBox x = d->bounds[keys[i].box];
        Vector3 s = Vector3Subtract(x.max, x.min);
        O->boxes[i] = (R3D_OccluderBox){ x, keys[i].box };
        if (B->count == 0) *B = (R3D_OccluderBlock){ .bounds = x, .first = i };
        B->bounds = (BoundingBox){ Vector3Min(B->bounds.min, x.min), Vector3Max(B->bounds.max, x.max) };
        B->side[0] = fmaxf(B->side[0], s.y * s.z);
        B->side[1] = fmaxf(B->side[1], s.z * s.x);
        B->side[2] = fmaxf(B->side[2], s.x * s.y);
        B->count++;
    }
    free(keys);
    return ok;
}

// The faces of box b that are drawn in every level, as R3D_AddOcclusionBox takes them. 0: it isn't drawn where it
// stands, or nothing says which faces are
static unsigned FacesDrawn(const R3D_BoxOccluders *O, const R3D_BoxOccluderFaces *from, int b)
{
    if ((from->absent && from->absent[b]) || (from->moving && from->moving[b])) return 0;
    const R3D_BoxLevels *L = from->levels;
    if (!from->hidden && !L) return 0;
    unsigned hidden = from->hidden ? from->hidden[b] : 0, faces = 0;
    for (int k = 0; L && k < 3; k++) hidden |= L->hidden[k][b];
    for (int f = 0; f < 6; f++) faces |= (hidden >> f & 1u) ? 0u : 1u << O->faceBit[f];
    return faces;
}

// About how many pixels of the buffer a box covers, `side` m2 across each axis; 0: out of view. For a block:
// at least as many as any of its boxes (block: it can be seen from any direction)
static float OccluderCover(const R3D_OcclusionView *v, BoundingBox box, const float side[3], bool block)
{
    const double mn[3] = { box.min.x, box.min.y, box.min.z }, mx[3] = { box.max.x, box.max.y, box.max.z };
    double to[3], d2 = 0.0, area = 0.0;
    for (int a = 0; a < 3; a++) {
        to[a] = v->eye[a] < mn[a] ? mn[a] - v->eye[a] : v->eye[a] > mx[a] ? v->eye[a] - mx[a] : 0.0;
        d2 += to[a] * to[a];
    }
    double dist2 = v->orthographic ? 1.0 : d2 > 0.01 ? d2 : 0.01, dist = sqrt(dist2);
    for (int a = 0; a < 3; a++) area += side[a] * (block ? 1.0 : v->orthographic ? fabs(v->forward[a]) : to[a] / dist);
    float cover = (float)(area / (dist2 * 4.0 * v->halfWidth * v->halfHeight) * OCCLUSION_WIDTH * OCCLUSION_HEIGHT);
    if (cover < (float)OCCLUSION_MIN_COVER) return 0.0f;
    // In view: its farthest corner inward of each side
    for (int k = 0; k < 5; k++) {
        double in = k == 4 ? -v->nearPlane : v->orthographic ? (k < 2 ? v->halfWidth : v->halfHeight) : 0.0;
        for (int a = 0; a < 3; a++) {
            double s = k < 2 ? v->right[a] : v->up[a], n = k == 4 ? v->forward[a] : k & 1 ? -s : s;
            if (k < 4 && !v->orthographic) n += v->forward[a] * (k < 2 ? v->halfWidth : v->halfHeight);
            in += n * ((n > 0.0 ? mx[a] : mn[a]) - v->eye[a]);
        }
        if (in <= 0.0) return 0.0f;
    }
    return cover;
}

// Does pick a cover less than b? (as much: the later one)
static inline bool PickLess(R3D_OccluderPick a, R3D_OccluderPick b)
{
    return a.cover < b.cover || (a.cover == b.cover && a.at > b.at);
}

// Puts a pick into the heap of n: at its end, or in place of the least one when it is full
static void PickAdd(R3D_OccluderPick *h, int *n, R3D_OccluderPick pick)
{
    int i;
    if (*n < R3D_OCCLUDER_MAX) {
        for (i = (*n)++; i > 0 && PickLess(pick, h[(i - 1) / 2]); i = (i - 1) / 2) h[i] = h[(i - 1) / 2];
    } else {
        if (!PickLess(h[0], pick)) return;
        for (i = 0; 2 * i + 1 < *n; ) {
            int c = 2 * i + 1;
            if (c + 1 < *n && PickLess(h[c + 1], h[c])) c++;
            if (!PickLess(h[c], pick)) break;
            h[i] = h[c];
            i = c;
        }
    }
    h[i] = pick;
}

// Adds box `at` to the picks when it covers enough of the view
static void PickBox(R3D_BoxOccluders *O, const R3D_BoxOccluderFaces *f, const R3D_OcclusionView *view, int at)
{
    BoundingBox b = O->boxes[at].bounds;
    Vector3 s = Vector3Subtract(b.max, b.min);
    R3D_OccluderPick pick = { OccluderCover(view, b, (float[3]){ s.y * s.z, s.z * s.x, s.x * s.y }, false), at };
    if (pick.cover == 0.0f || (O->pickCount == R3D_OCCLUDER_MAX && !PickLess(O->picks[0], pick))) return;
    if (FacesDrawn(O, f, O->boxes[at].box)) PickAdd(O->picks, &O->pickCount, pick);
}

// This view's picks. Any choice is right, a better one only hides more: so the last frame's are kept and one
// eighth of the candidates looked through again, all of them after a jump (or without a last frame)
static void PickBoxes(R3D_BoxOccluders *O, const R3D_BoxOccluderFaces *f, const R3D_OcclusionView *view)
{
    const R3D_OcclusionView *w = &O->view;
    double moved = 0.0, along = 0.0;
    for (int a = 0; a < 3; a++) {
        moved += (view->eye[a] - w->eye[a]) * (view->eye[a] - w->eye[a]);
        along += view->forward[a] * w->forward[a];
    }
    bool all = O->pickCount == 0 || moved > 1.0 || along < 0.99 || view->orthographic != w->orthographic;
    R3D_OccluderPick last[R3D_OCCLUDER_MAX];
    int count = all ? 0 : O->pickCount;
    memcpy(last, O->picks, sizeof(R3D_OccluderPick) * (size_t)count);
    O->view = *view;
    O->turn = (O->turn + 1) % OCCLUSION_TURNS;
    O->pickCount = 0;
    for (int i = 0; i < count; i++)
        if (last[i].at / OCCLUSION_BLOCK % OCCLUSION_TURNS != O->turn) PickBox(O, f, view, last[i].at);
    for (int k = all ? 0 : O->turn; k < O->blockCount; k += all ? 1 : OCCLUSION_TURNS) {
        const R3D_OccluderBlock *B = &O->blocks[k];
        float most = OccluderCover(view, B->bounds, B->side, true);
        if (most == 0.0f || (O->pickCount == R3D_OCCLUDER_MAX && most < O->picks[0].cover)) continue;
        for (int i = B->first; i < B->first + B->count; i++) PickBox(O, f, view, i);
    }
}

bool R3D_BeginBoxOccluders(R3D_BoxOccluders *O, const R3D_BoxOccluderFaces *f, const R3D_OcclusionView *view)
{
    O->on = false;
    O->asked = O->hidden = 0;
    PickBoxes(O, f, view);
    if (O->pickCount == 0 || !R3D_BeginOcclusion(&O->buffer, OCCLUSION_WIDTH, OCCLUSION_HEIGHT, view)) return false;
    for (int i = 0; i < O->pickCount; i++) {
        const R3D_OccluderBox *B = &O->boxes[O->picks[i].at];
        BoundingBox b = B->bounds;
        R3D_AddOcclusionBox(&O->buffer, (float[3]){ b.min.x, b.min.y, b.min.z }, (float[3]){ b.max.x, b.max.y, b.max.z }, FacesDrawn(O, f, B->box));
    }
    R3D_FinishOcclusion(&O->buffer);
    return O->on = true;
}

bool R3D_IsBehindBoxes(R3D_BoxOccluders *O, BoundingBox b)
{
    if (!O->on) return false;
    bool hidden = R3D_IsOcclusionHidden(&O->buffer, (float[3]){ b.min.x, b.min.y, b.min.z }, (float[3]){ b.max.x, b.max.y, b.max.z });
    O->asked++;
    O->hidden += hidden;
    return hidden;
}

void R3D_RateBoxOccluders(R3D_BoxOccluders *O)
{
    if (O->on && O->hidden < OCCLUSION_PAYS + O->asked / 8) O->pause = OCCLUSION_PAUSE;
}

R3D_OcclusionView R3D_GetCameraOcclusionView(Camera3D camera)
{
    Vector3 f = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    Vector3 r = Vector3Normalize(Vector3CrossProduct(f, camera.up)), u = Vector3CrossProduct(r, f);
    R3D_OcclusionView v = { .eye = { camera.position.x, camera.position.y, camera.position.z }, .right = { r.x, r.y, r.z },
                  .up = { u.x, u.y, u.z }, .forward = { f.x, f.y, f.z },
                  .nearPlane = rlGetCullDistanceNear(), .farPlane = rlGetCullDistanceFar(),
                  .orthographic = camera.projection == CAMERA_ORTHOGRAPHIC };
    v.halfHeight = v.orthographic ? camera.fovy * 0.5 : tan(camera.fovy * DEG2RAD * 0.5);
    return v;
}

bool R3D_GetFrustumOcclusionView(Camera3D camera, const R3D_Frustum *frustum, R3D_OcclusionView *out)
{
    R3D_OcclusionView v = R3D_GetCameraOcclusionView(camera);
    static const int SIDE[4] = { R3D_PLANE_LEFT, R3D_PLANE_RIGHT, R3D_PLANE_BOTTOM, R3D_PLANE_TOP };
    double half[4];
    for (int k = 0; k < 4; k++) {
        Vector4 P = frustum->planes[SIDE[k]];
        const double n[3] = { P.x, P.y, P.z };
        double side = 0.0, other = 0.0, ahead = 0.0, off = P.w;
        for (int a = 0; a < 3; a++) {
            side += n[a] * (k < 2 ? v.right[a] : v.up[a]) * (k & 1 ? -1.0 : 1.0);
            other += n[a] * (k < 2 ? v.up[a] : v.right[a]);
            ahead += n[a] * v.forward[a];
            off += n[a] * v.eye[a];
        }
        // (not a number: false too)
        if (!(side > 0.01 && fabs(other) < 1e-3)) return false;
        if (v.orthographic ? !(fabs(ahead) < 1e-3) : !(fabs(off) < 2e-3)) return false;
        half[k] = v.orthographic ? off / side : ahead / side;
    }
    if (!(half[0] > 0.0 && fabs(half[1] - half[0]) < 1e-3 * half[0])) return false;
    if (!(fabs(half[2] - v.halfHeight) < 1e-3 * v.halfHeight && fabs(half[3] - v.halfHeight) < 1e-3 * v.halfHeight)) return false;
    v.halfWidth = 0.5 * (half[0] + half[1]);
    // The near plane too is the frustum's: the clip distances may be the next frame's by now (1 mm for its float)
    Vector4 N = frustum->planes[R3D_PLANE_FRONT];
    double near = -(N.x * v.eye[0] + N.y * v.eye[1] + N.z * v.eye[2] + N.w);
    if (!(near > 0.0 && near < v.farPlane)) return false;
    v.nearPlane = near + 1e-3;
    *out = v;
    return true;
}
