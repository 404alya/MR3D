/* r3d_box_volumes.c -- R3D Box Volumes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_box_volumes.h>
#include <r3d/r3d_draw.h>
#include <raymath.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <glad.h>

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

#define HASH_START          14695981039346656037ULL
#define WINDOWS_MAX         16      // R3D_UpdateBoxOcclusion: more changed boxes: one window around all of them

// floorf(v) as an int, clamped (NaN -> 0): a box far outside any sane scene must not overflow a cell index
static int CellKey(float v)
{
    float f = floorf(v);
    if (f != f) return 0;
    return f < -1e8f ? -100000000 : f > 1e8f ? 100000000 : (int)f;
}
static unsigned long long Hash(unsigned long long h, const void *data, size_t size)     // FNV-1a
{
    const unsigned char *p = data;
    for (size_t i = 0; i < size; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// Box b's turned form, NULL for an axis-aligned box
static inline const R3D_TurnedBox *TurnedOf(const R3D_BoxList *d, int b)
{
    return d->turnedOf && d->turnedOf[b] >= 0 ? &d->turned[d->turnedOf[b]] : NULL;
}

static inline bool LeftOut(const R3D_BoxList *d, int b)
{
    return (d->moving && d->moving[b]) || (d->absent && d->absent[b]);
}

// ========================================
// REGIONS
// ========================================

// GL_MAX_3D_TEXTURE_SIZE of the current context (0 = unknown)
static int Max3DTextureSize(void)
{
    int v = 0;
    if (!IsWindowReady()) return v;     // (no context: a compiled map's volume is baked without a window)
    glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &v);
    return v;
}

// Shrinks r on every axis that would need more than the GPU's 3D texture size in voxels
// (a long thin map: an object 20 km out made the occlusion volume 23153 voxels long, the
// upload failed with GL_INVALID_VALUE and AO silently went off). The kept part is centred
// on `center` and stays inside r. Logs what it cut.
BoundingBox R3D_ClampVolumeRegion(BoundingBox r, Vector3 center, float voxel, const char *what)
{
    int max3D = Max3DTextureSize();
    if (max3D <= 2) return r;
    float maxSize = (float)(max3D - 1) * voxel;    // ceil(size / voxel) <= max3D with room for rounding
    Vector3 c = Vector3Clamp(center, r.min, r.max);
    float3 rlo = Vector3ToFloatV(r.min), rhi = Vector3ToFloatV(r.max);
    for (int a = 0; a < 3; a++) {
        float *l = &rlo.v[a], *h = &rhi.v[a];
        if (*h - *l <= maxSize) continue;
        float rmin = *l, rmax = *h, cc = Vector3ToFloatV(c).v[a];
        float lo = cc - maxSize * 0.5f, hi = cc + maxSize * 0.5f;
        if (lo < rmin) { hi += rmin - lo; lo = rmin; }
        if (hi > rmax) { lo -= hi - rmax; hi = rmax; }
        TraceLog(LOG_WARNING, "R3D: %s: %c extent %.0f m is %.0f voxels of %.2f m, over the GPU's 3D texture limit %d: "
                 "only %.0f..%.0f is covered", what, "xyz"[a], rmax - rmin, (double)ceilf((rmax - rmin) / voxel), voxel, max3D, lo, hi);
        *l = lo;
        *h = hi;
    }
    r = (BoundingBox){ { rlo.v[0], rlo.v[1], rlo.v[2] }, { rhi.v[0], rhi.v[1], rhi.v[2] } };
    return r;
}

// The bounds (+2 m), cut to the GPU's 3D texture size per axis, then shrunk around
// `center` until they fit `budget` voxels
BoundingBox R3D_FitVolumeRegion(BoundingBox r, Vector3 center, float voxel, double budget, const char *what)
{
    r.min = Vector3SubtractValue(r.min, 2.0f);
    r.max = Vector3AddValue(r.max, 2.0f);
    r = R3D_ClampVolumeRegion(r, center, voxel, what);
    Vector3 size = Vector3Subtract(r.max, r.min);
    double voxels = (double)(size.x / voxel) * (size.y / voxel) * (size.z / voxel);
    if (voxels > budget) {
        float s = (float)cbrt(budget / voxels);
        Vector3 c = Vector3Clamp(center, r.min, r.max), half = Vector3Scale(size, 0.5f * s);
        float3 lo = Vector3ToFloatV(Vector3Subtract(c, half)), hi = Vector3ToFloatV(Vector3Add(c, half));
        // keep the shrunk box inside the content bounds where it fits
        for (int a = 0; a < 3; a++) {
            float *l = &lo.v[a], *h = &hi.v[a];
            float rmin = Vector3ToFloatV(r.min).v[a], rmax = Vector3ToFloatV(r.max).v[a];
            if (*l < rmin) { *h += rmin - *l; *l = rmin; }
            if (*h > rmax) { *l -= *h - rmax; *h = rmax; }
        }
        r = (BoundingBox){ { lo.v[0], lo.v[1], lo.v[2] }, { hi.v[0], hi.v[1], hi.v[2] } };
    }
    return r;
}

void R3D_GetVolumeSize(BoundingBox region, float voxel, int dim[3])
{
    int max3D = Max3DTextureSize();
    for (int a = 0; a < 3; a++) {
        float size = Vector3ToFloatV(region.max).v[a] - Vector3ToFloatV(region.min).v[a];
        float n = ceilf(size / voxel);          // (checked as a float: an empty or huge region fits no int)
        dim[a] = !(n >= 2.0f) ? 2 : n > 1e9f ? 1000000000 : (int)n;
        if (max3D > 2 && dim[a] > max3D) dim[a] = max3D;    // (float rounding; the region is cut already)
    }
}

// ========================================
// DISTANCES TO THE BOXES
// ========================================

// One box into dist[], the voxels [wlo, wlo + wdim) of the volume (x fastest): each of them within
// R3D_BOX_DISTANCE_MAX of the box keeps the minimum of its value and its distance to the box (outside:
// the distance, inside: minus the depth). axis: scratch of wdim[0] + wdim[1] + wdim[2] floats.
// A voxel's value is the minimum over the boxes, whatever their order or the window.
static void AoSplatBox(const BoundingBox *box, const float *rmin, float voxel, const int wlo[3], const int wdim[3],
                       float *dist, float *axis)
{
    const float bmin[3] = { box->min.x, box->min.y, box->min.z }, bmax[3] = { box->max.x, box->max.y, box->max.z };
    int lo[3], hi[3];
    float *ax[3] = { axis, axis + wdim[0], axis + wdim[0] + wdim[1] };
    for (int a = 0; a < 3; a++) {
        // voxel centres c = rmin + (i + 0.5) * voxel within R3D_BOX_DISTANCE_MAX of the box
        lo[a] = CellKey((bmin[a] - R3D_BOX_DISTANCE_MAX - rmin[a]) / voxel - 0.5f);
        hi[a] = -CellKey(-((bmax[a] + R3D_BOX_DISTANCE_MAX - rmin[a]) / voxel - 0.5f));  // = ceil
        if (lo[a] < wlo[a]) lo[a] = wlo[a];
        if (hi[a] > wlo[a] + wdim[a] - 1) hi[a] = wlo[a] + wdim[a] - 1;
        if (lo[a] > hi[a]) return;
        // per axis: outside distance (> 0), or minus the distance to the nearer face (<= 0)
        for (int i = lo[a]; i <= hi[a]; i++) {
            float c = rmin[a] + ((float)i + 0.5f) * voxel;
            ax[a][i - wlo[a]] = c < bmin[a] ? bmin[a] - c : c > bmax[a] ? c - bmax[a] : -fminf(c - bmin[a], bmax[a] - c);
        }
    }
    for (int z = lo[2]; z <= hi[2]; z++) {
        float dz = ax[2][z - wlo[2]];
        for (int y = lo[1]; y <= hi[1]; y++) {
            float dy = ax[1][y - wlo[1]];
            float oz = fmaxf(dz, 0.0f), oy = fmaxf(dy, 0.0f), syz = oy * oy + oz * oz;
            if (syz >= R3D_BOX_DISTANCE_MAX * R3D_BOX_DISTANCE_MAX) continue;
            float iyz = fmaxf(dy, dz);     // <= 0 only when inside on both axes
            float *row = dist + ((size_t)(z - wlo[2]) * wdim[1] + (y - wlo[1])) * wdim[0];
            for (int x = lo[0]; x <= hi[0]; x++) {
                float dx = ax[0][x - wlo[0]], e;
                if (dx <= 0.0f && iyz <= 0.0f) e = fmaxf(dx, iyz);     // inside: minus the depth
                else {
                    float ox = fmaxf(dx, 0.0f);
                    e = sqrtf(ox * ox + syz);
                }
                // union of boxes: the minimum (outside: the nearest box, inside: the deepest)
                if (e < row[x - wlo[0]]) row[x - wlo[0]] = e;
            }
        }
    }
}

// A turned box into dist[] the same way: the voxels within R3D_BOX_DISTANCE_MAX of its AABB `box`, each
// centre taken into the box's own frame for its distance to the box (outside: the distance,
// inside: minus the depth)
static void AoSplatTurned(const R3D_TurnedBox *t, const BoundingBox *box, const float *rmin, float voxel, const int wlo[3],
                          const int wdim[3], float *dist)
{
    const float bmin[3] = { box->min.x, box->min.y, box->min.z }, bmax[3] = { box->max.x, box->max.y, box->max.z };
    const float h[3] = { t->size.x * 0.5f, t->size.y * 0.5f, t->size.z * 0.5f };
    int lo[3], hi[3];
    for (int a = 0; a < 3; a++) {
        lo[a] = CellKey((bmin[a] - R3D_BOX_DISTANCE_MAX - rmin[a]) / voxel - 0.5f);
        hi[a] = -CellKey(-((bmax[a] + R3D_BOX_DISTANCE_MAX - rmin[a]) / voxel - 0.5f));
        if (lo[a] < wlo[a]) lo[a] = wlo[a];
        if (hi[a] > wlo[a] + wdim[a] - 1) hi[a] = wlo[a] + wdim[a] - 1;
        if (lo[a] > hi[a]) return;
    }
    for (int z = lo[2]; z <= hi[2]; z++)
        for (int y = lo[1]; y <= hi[1]; y++) {
            float *row = dist + ((size_t)(z - wlo[2]) * wdim[1] + (y - wlo[1])) * wdim[0];
            for (int x = lo[0]; x <= hi[0]; x++) {
                Vector3 c = { rmin[0] + ((float)x + 0.5f) * voxel, rmin[1] + ((float)y + 0.5f) * voxel, rmin[2] + ((float)z + 0.5f) * voxel };
                Vector3 r = Vector3Subtract(c, t->center);
                float q[3], out = 0.0f, in = -INFINITY;
                for (int a = 0; a < 3; a++) {
                    q[a] = fabsf(Vector3DotProduct(r, t->axis[a])) - h[a];
                    out += q[a] > 0.0f ? q[a] * q[a] : 0.0f;
                    in = fmaxf(in, q[a]);
                }
                float e = in <= 0.0f ? in : sqrtf(out);
                if (e < row[x - wlo[0]]) row[x - wlo[0]] = e;
            }
        }
}

// Box b of d into dist[] (AoSplatBox, or AoSplatTurned for a turned box)
static void AoSplat(const R3D_BoxList *d, int b, const float *rmin, float voxel, const int wlo[3], const int wdim[3],
                    float *dist, float *axis)
{
    if (LeftOut(d, b)) return;     // (a movable unit's box, or one left
                                                                        //  out: in no static cache)
    const R3D_TurnedBox *t = TurnedOf(d, b);
    if (t) AoSplatTurned(t, &d->bounds[b], rmin, voxel, wlo, wdim, dist);
    else AoSplatBox(&d->bounds[b], rmin, voxel, wlo, wdim, dist, axis);
}

static unsigned char AoByte(float dist)
{
    float v = (Clamp(dist, R3D_BOX_DISTANCE_MIN, R3D_BOX_DISTANCE_MAX) - R3D_BOX_DISTANCE_MIN) / (R3D_BOX_DISTANCE_MAX - R3D_BOX_DISTANCE_MIN);
    return (unsigned char)(v * 255.0f + 0.5f);
}

static void UploadOcclusion(const R3D_BoxOcclusion *o)
{
    R3D_SetWorldOcclusion(o->grid, o->dim[0], o->dim[1], o->dim[2], o->region.min, o->voxel, R3D_BOX_DISTANCE_MIN,
                          R3D_BOX_DISTANCE_MAX, o->intensity);
}

void R3D_FreeBoxOcclusion(R3D_BoxOcclusion *o)
{
    free(o->grid);
    o->grid = NULL;
}

bool R3D_BakeBoxOcclusion(R3D_BoxOcclusion *o, const R3D_BoxList *d, BoundingBox region, const int dim[3], float voxel, float intensity)
{
    double t0 = GetTime();
    R3D_FreeBoxOcclusion(o);
    size_t count = (size_t)dim[0] * dim[1] * dim[2];
    unsigned char *grid = malloc(count);
    float *dist = malloc(count * sizeof(float));
    float *axis = malloc(sizeof(float) * (dim[0] + dim[1] + dim[2]));
    if (!grid || !dist || !axis) {
        free(grid); free(dist); free(axis);
        TraceLog(LOG_WARNING, "R3D: occlusion volume: out of memory (%d x %d x %d)", dim[0], dim[1], dim[2]);
        return false;
    }
    // dist > 0: distance to the nearest box outside all boxes; <= 0: minus the depth inside
    for (size_t i = 0; i < count; i++) dist[i] = R3D_BOX_DISTANCE_MAX;
    static const int ZERO[3] = { 0, 0, 0 };
    const float rmin[3] = { region.min.x, region.min.y, region.min.z };
    for (int b = 0; b < d->count; b++) AoSplat(d, b, rmin, voxel, ZERO, dim, dist, axis);
    for (size_t i = 0; i < count; i++) grid[i] = AoByte(dist[i]);
    free(dist); free(axis);
    *o = (R3D_BoxOcclusion){ .grid = grid, .dim = { dim[0], dim[1], dim[2] }, .region = region, .voxel = voxel, .intensity = intensity };
    UploadOcclusion(o);
    TraceLog(LOG_INFO, "R3D: occlusion volume %d x %d x %d (%.1f MB, %.2f m voxels) baked in %.0f ms",
             dim[0], dim[1], dim[2], (size_t)dim[0] * dim[1] * dim[2] / (1024.0 * 1024.0), voxel, (GetTime() - t0) * 1000.0);
    return true;
}

// The voxels within R3D_BOX_DISTANCE_MAX of box b (AoSplatBox's range), clipped to the volume; false if none
static bool AoWindow(const R3D_BoxOcclusion *o, BoundingBox b, int lo[3], int hi[3])
{
    const float rmin[3] = { o->region.min.x, o->region.min.y, o->region.min.z };
    const float bmin[3] = { b.min.x, b.min.y, b.min.z }, bmax[3] = { b.max.x, b.max.y, b.max.z };
    for (int a = 0; a < 3; a++) {
        lo[a] = CellKey((bmin[a] - R3D_BOX_DISTANCE_MAX - rmin[a]) / o->voxel - 0.5f);
        hi[a] = -CellKey(-((bmax[a] + R3D_BOX_DISTANCE_MAX - rmin[a]) / o->voxel - 0.5f));
        if (lo[a] < 0) lo[a] = 0;
        if (hi[a] > o->dim[a] - 1) hi[a] = o->dim[a] - 1;
        if (lo[a] > hi[a]) return false;
    }
    return true;
}

bool R3D_UpdateBoxOcclusion(R3D_BoxOcclusion *o, const R3D_BoxList *d, const BoundingBox *changed, int count)
{
    int wins = count <= WINDOWS_MAX ? count : 1;
    for (int w = 0; w < wins; w++) {
        int lo[3], hi[3], wdim[3];
        bool any = false;
        if (wins == count) any = AoWindow(o, changed[w], lo, hi);
        else {
            // one window around every changed box
            for (int k = 0; k < count; k++) {
                int l[3], h[3];
                if (!AoWindow(o, changed[k], l, h)) continue;
                for (int a = 0; a < 3; a++) {
                    lo[a] = any && lo[a] < l[a] ? lo[a] : l[a];
                    hi[a] = any && hi[a] > h[a] ? hi[a] : h[a];
                }
                any = true;
            }
        }
        if (!any) continue;
        for (int a = 0; a < 3; a++) wdim[a] = hi[a] - lo[a] + 1;
        size_t vol = (size_t)wdim[0] * wdim[1] * wdim[2];
        float *dist = malloc(vol * sizeof(float)), *axis = malloc(sizeof(float) * (wdim[0] + wdim[1] + wdim[2]));
        if (!dist || !axis) { free(dist); free(axis); return false; }
        for (size_t i = 0; i < vol; i++) dist[i] = R3D_BOX_DISTANCE_MAX;
        const float rmin[3] = { o->region.min.x, o->region.min.y, o->region.min.z };
        for (int b = 0; b < d->count; b++)
            AoSplat(d, b, rmin, o->voxel, lo, wdim, dist, axis);
        for (int z = 0; z < wdim[2]; z++)
            for (int y = 0; y < wdim[1]; y++) {
                unsigned char *row = o->grid + ((size_t)(z + lo[2]) * o->dim[1] + (y + lo[1])) * o->dim[0] + lo[0];
                const float *src = dist + ((size_t)z * wdim[1] + y) * wdim[0];
                for (int x = 0; x < wdim[0]; x++) row[x] = AoByte(src[x]);
            }
        free(dist);
        free(axis);
    }
    UploadOcclusion(o);
    return true;
}

// ========================================
// SKY VISIBILITY
// ========================================

// Sky-visibility volume (R3D_SetSkyVisibility): how much sky each voxel sees, which the ambient
// pass multiplies the ambient light (the sky's IBL) by, so a room no sky reaches is dark however bright
// the sky is outside. R3D's ambient light is the same everywhere; SSAO, SSIL and the occlusion volume
// above only darken within a few metres. Two passes over the voxels near a surface (the only ones the
// ambient pass reads: one voxel out along the normal, trilinear), each ray tested against the boxes
// through the colliders' BVH (models and shapes are not in it, like the occlusion volume):
//   1. up: the share of SKY_UP_RAYS cosine-weighted rays into the upper hemisphere that hit no box
//      within SKY_RAY_LENGTH (the sky seen directly);
//   2. out: the mean over SKY_ALL_RAYS rays in every direction of 1 for a ray that hits nothing, else
//      the hit surface's `up` (one bounce: a wall or a floor that sees the sky passes it on), so an
//      outdoor street is ~1, a room with a window a fraction, a corridor deep inside a block 0.
// Voxels inside a box take the darkest of their free neighbours (for the trilinear filter); voxels farther
// than SKY_BAND voxels from every box are open (255). A third pass (SkyEdges) records per voxel where the
// boxes cut the segments to its +x, +y, +z neighbours' centres, so the ambient pass (R3D patch 53) leaves
// out of its read the voxels a wall separates from the point it reads. The rays of each voxel are turned about the
// vertical by a hash of its index (noise instead of banding); threads take z slices, and every voxel's
// value depends only on the boxes, so the bytes are the same however many threads run.
#define SKY_UP_RAYS         16
#define SKY_ALL_RAYS        32
#define SKY_RAY_LENGTH      80.0f       // pass 1: farther than this is sky
#define SKY_BOUNCE_LENGTH   40.0f       // pass 2: farther than this counts as open
#define SKY_OPEN            153         // pass 1 at least this (0.6): pass 2 keeps it (outdoors)
#define SKY_BAND            2.0f        // voxels: those within this many voxels of a box are computed
#define SKY_THREADS         16          // at most (with the calling thread)
#define SKY_BAKE_VERSION    1           // bump when the bake gives other values for the same boxes (a compiled
                                        // map's stored volume then no longer fits and is baked at load)
#define SKY_SLAB            8           // z slices a thread takes at a time for the distances
#define SKY_GRID_MARGIN     8.0f        // m: boxes this far outside the volume still block its rays
#define SKY_GRID_CELLS      (8.0 * 1024.0 * 1024.0)   // at most (cells grow past 2 voxels to stay under)

// The boxes by cell of a uniform grid over the volume (+ SKY_GRID_MARGIN): cell c holds
// boxes[start[c] .. start[c + 1]), the boxes whose bounds overlap it (turned ones by their AABB)
typedef struct {
    float gmin[3], cell;
    int gdim[3];
    uint32_t *start;
    int *boxes;
    // For the rays (SkyRay), the same boxes again: the axis-aligned ones by their bounds, four side by side,
    // cell c's blocks[blockStart[c] .. blockStart[c + 1]); the turned ones by index, turned[turnedStart[c] ..
    // turnedStart[c + 1]) (NULL without any)
    struct SkyBlock *blocks;
    uint32_t *blockStart;
    int *turned;
    uint32_t *turnedStart;
    unsigned char *empty;       // per cell: 0 when a box is in it, else how many cells away (at most 255, counted
                                // along the axis it is farthest on) the nearest cell with one is
} SkyGrid;

// Four boxes' bounds: b[0..2] their minima (x, y, z), b[3..5] their maxima. Unused places hold a box that
// no ray reaches within its length
typedef struct SkyBlock { float b[6][4]; } SkyBlock;
#define SKY_NOWHERE         1e30f

typedef struct {
    const R3D_BoxList *d;
    float *dist;                            // signed distance from each voxel centre to the boxes (pass 0)
    unsigned char *up, *out;                // pass 1 / pass 2 results (up: solid voxels already filled)
    uint16_t *edge;                         // pass 3: where boxes cut the segments to the +x, +y, +z
                                            //   neighbours' centres (SkyEdges)
    float rmin[3], voxel, band;
    int dim[3], pass;
    SkyGrid grid;
    Vector3 upDir[SKY_UP_RAYS], allDir[SKY_ALL_RAYS];
    atomic_int next;                        // the next z slice to take
    atomic_int done;                        // pass 0: the slices finished
    atomic_bool *cancel;                    // set: nobody wants the volume any more (NULL: never)
} SkyJob;

// The grid's cell range [lo, hi] of bounds b, false when it misses the grid
static bool SkyGridRange(const SkyGrid *g, const BoundingBox *b, int lo[3], int hi[3])
{
    const float mn[3] = { b->min.x, b->min.y, b->min.z }, mx[3] = { b->max.x, b->max.y, b->max.z };
    for (int a = 0; a < 3; a++) {
        lo[a] = CellKey((mn[a] - g->gmin[a]) / g->cell);
        hi[a] = CellKey((mx[a] - g->gmin[a]) / g->cell);
        if (lo[a] < 0) lo[a] = 0;
        if (hi[a] > g->gdim[a] - 1) hi[a] = g->gdim[a] - 1;
        if (lo[a] > hi[a]) return false;
    }
    return true;
}

static void SkyGridFree(SkyGrid *g)
{
    free(g->start);
    free(g->boxes);
    free(g->blocks);
    free(g->blockStart);
    free(g->turned);
    free(g->turnedStart);
    free(g->empty);
    memset(g, 0, sizeof(*g));
}

// The grid's second half, what SkyRay reads (blocks, turned, empty), from the box lists. False when out of
// memory (the caller frees the grid)
static bool SkyGridRays(SkyGrid *g, const R3D_BoxList *d, size_t cells)
{
    g->blockStart = malloc((cells + 1) * sizeof(uint32_t));
    g->empty = malloc(cells);
    if (!g->blockStart || !g->empty) return false;

    // Counts first: the blocks and turned boxes of each cell
    size_t blocks = 0, turned = 0;
    for (size_t c = 0; c < cells; c++) {
        uint32_t plain = 0;
        for (uint32_t k = g->start[c]; k < g->start[c + 1]; k++) {
            if (TurnedOf(d, g->boxes[k])) turned++;
            else plain++;
        }
        g->blockStart[c] = (uint32_t)blocks;
        blocks += (plain + 3) / 4;
        g->empty[c] = g->start[c + 1] > g->start[c] ? 0 : 255;
    }
    g->blockStart[cells] = (uint32_t)blocks;
    g->blocks = malloc(sizeof(SkyBlock) * (blocks ? blocks : 1));
    if (!g->blocks) return false;
    if (turned) {
        g->turned = malloc(turned * sizeof(int));
        g->turnedStart = malloc((cells + 1) * sizeof(uint32_t));
        if (!g->turned || !g->turnedStart) return false;
    }

    turned = 0;
    for (size_t c = 0; c < cells; c++) {
        SkyBlock *B = g->blocks + g->blockStart[c];
        int lane = 0;
        if (g->turnedStart) g->turnedStart[c] = (uint32_t)turned;
        for (uint32_t k = g->start[c]; k < g->start[c + 1]; k++) {
            int i = g->boxes[k];
            if (TurnedOf(d, i)) {
                g->turned[turned++] = i;
                continue;
            }
            for (int a = 0; a < 3; a++) {
                B->b[a][lane] = Vector3ToFloatV(d->bounds[i].min).v[a];
                B->b[a + 3][lane] = Vector3ToFloatV(d->bounds[i].max).v[a];
            }
            if (++lane == 4) { lane = 0; B++; }
        }
        for (; lane > 0 && lane < 4; lane++)
            for (int a = 0; a < 6; a++) B->b[a][lane] = SKY_NOWHERE;
    }
    if (g->turnedStart) g->turnedStart[cells] = (uint32_t)turned;

    // How far the nearest cell with a box is: the steps to it over faces, edges and corners. Two sweeps, each
    // cell taking the least of the 13 neighbours the sweep has passed, plus one
    const int nx = g->gdim[0], ny = g->gdim[1], nz = g->gdim[2];
    for (int sweep = 0; sweep < 2; sweep++) {
        const int s = sweep == 0 ? -1 : 1;      // where the passed neighbours lie
        for (int n = 0; n < nz; n++)
            for (int m = 0; m < ny; m++)
                for (int l = 0; l < nx; l++) {
                    const int z = s < 0 ? n : nz - 1 - n, y = s < 0 ? m : ny - 1 - m, x = s < 0 ? l : nx - 1 - l;
                    unsigned char *at = &g->empty[((size_t)z * ny + y) * nx + x];
                    int least = *at;
                    if (least == 0) continue;
                    for (int k = 0; k < 13; k++) {
                        // the 9 of the plane before, the 3 of the row before, the cell before
                        const int dz = k < 9 ? s : 0, dy = k < 9 ? k / 3 - 1 : k < 12 ? s : 0;
                        const int dx = k < 9 ? k % 3 - 1 : k < 12 ? k - 10 : s;
                        const int qx = x + dx, qy = y + dy, qz = z + dz;
                        if (qx < 0 || qx >= nx || qy < 0 || qy >= ny || qz < 0 || qz >= nz) continue;
                        const int v = g->empty[((size_t)qz * ny + qy) * nx + qx] + 1;
                        if (v < least) least = v;
                    }
                    *at = (unsigned char)least;
                }
    }
    return true;
}

// Builds the grid of d's boxes over region (grown by SKY_GRID_MARGIN; cells of about 2 voxels, at most
// SKY_GRID_CELLS of them). False when out of memory
static bool SkyGridBuild(SkyGrid *g, const R3D_BoxList *d, BoundingBox region, float voxel)
{
    memset(g, 0, sizeof(*g));
    Vector3 lo = Vector3SubtractValue(region.min, SKY_GRID_MARGIN), hi = Vector3AddValue(region.max, SKY_GRID_MARGIN);
    Vector3 size = Vector3Subtract(hi, lo);
    g->cell = fmaxf(2.0f * voxel, (float)cbrt((double)size.x * size.y * size.z / SKY_GRID_CELLS));
    memcpy(g->gmin, &lo, sizeof(g->gmin));
    size_t cells = 1;
    for (int a = 0; a < 3; a++) {
        float n = ceilf(Vector3ToFloatV(size).v[a] / g->cell);     // (checked as a float: see AoLayout)
        g->gdim[a] = !(n >= 1.0f) ? 1 : n > 1e9f ? 1000000000 : (int)n;
        cells *= (size_t)g->gdim[a];
    }
    g->start = calloc(cells + 1, sizeof(uint32_t));
    if (!g->start) return false;
    // counts (in start[c + 1]), their running sums (start[c]: where cell c begins), then the boxes
    size_t total = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int b = 0; b < d->count; b++) {
            if (LeftOut(d, b)) continue;
            int l[3], h[3];
            if (!SkyGridRange(g, &d->bounds[b], l, h)) continue;
            for (int z = l[2]; z <= h[2]; z++)
                for (int y = l[1]; y <= h[1]; y++)
                    for (int x = l[0]; x <= h[0]; x++) {
                        size_t c = ((size_t)z * g->gdim[1] + y) * g->gdim[0] + x;
                        if (pass == 0) g->start[c + 1]++;
                        else g->boxes[g->start[c]++] = b;
                    }
        }
        if (pass == 0) {
            for (size_t c = 0; c < cells; c++) g->start[c + 1] += g->start[c];
            total = g->start[cells];
            g->boxes = malloc(sizeof(int) * (total ? total : 1));
            if (!g->boxes) { SkyGridFree(g); return false; }
        }
    }
    // start[c] was the write cursor of cell c, so it ends at cell c's end: shift right by one cell
    for (size_t c = cells; c > 0; c--) g->start[c] = g->start[c - 1];
    g->start[0] = 0;
    if (SkyGridRays(g, d, cells)) return true;
    SkyGridFree(g);
    return false;
}

// Where the ray o + t dir (any t >= 0) hits the turned box T first (t >= 0; a box the origin is inside
// doesn't count), or INFINITY: the slab test in the box's own frame
static float SkyRayTurned(const R3D_TurnedBox *T, Vector3 o, Vector3 dir)
{
    const Vector3 rel = Vector3Subtract(o, T->center);
    float b0 = -INFINITY, b1 = INFINITY;
    for (int a = 0; a < 3; a++) {
        float dd = Vector3DotProduct(dir, T->axis[a]), to = Vector3DotProduct(rel, T->axis[a]);
        float inv = fabsf(dd) > 1e-12f ? 1.0f / dd : (dd < 0.0f ? -1e12f : 1e12f);
        float hi = Vector3ToFloatV(T->size).v[a] * 0.5f, lo = -hi;
        float a1 = (lo - to) * inv, a2 = (hi - to) * inv;
        if (a1 > a2) { float t = a1; a1 = a2; a2 = t; }
        b0 = fmaxf(b0, a1);
        b1 = fminf(b1, a2);
    }
    return b0 > b1 || b0 < 0.0f ? INFINITY : b0;
}

// The same for the four boxes of B: the nearest hit. near[a], far[a]: the rows of B->b with the planes the
// ray meets first and last on axis a (by the direction's sign). Written as plain loops over the four, which
// the compiler turns into vector code
static inline float SkyRayBlock(const SkyBlock *B, const float O[3], const float inv[3], const int near[3], const int far[3])
{
    float b0[4], b1[4], t[4];
    for (int k = 0; k < 4; k++) {
        b0[k] = (B->b[near[0]][k] - O[0]) * inv[0];
        b1[k] = (B->b[far[0]][k] - O[0]) * inv[0];
    }
    for (int a = 1; a < 3; a++) {
        const float *n = B->b[near[a]], *f = B->b[far[a]];
        const float o = O[a], i = inv[a];
        for (int k = 0; k < 4; k++) {
            float a1 = (n[k] - o) * i, a2 = (f[k] - o) * i;
            b0[k] = a1 > b0[k] ? a1 : b0[k];
            b1[k] = a2 < b1[k] ? a2 : b1[k];
        }
    }
    for (int k = 0; k < 4; k++) {
        t[k] = b0[k] > b1[k] ? INFINITY : b0[k];
        t[k] = b0[k] < 0.0f ? INFINITY : t[k];
    }
    float l = t[1] < t[0] ? t[1] : t[0], r = t[3] < t[2] ? t[3] : t[2];
    return r < l ? r : l;
}

// The nearest box hit along o + t * dir with 0 <= t <= maxT, walking the grid's cells along the ray
// (3-D DDA) from o, which lies in the grid; INFINITY when none (also when the ray leaves the grid).
// any: some hit is enough (pass 1), not the nearest
static float SkyRay(const SkyJob *J, Vector3 o, Vector3 dir, float maxT, bool any)
{
    const SkyGrid *g = &J->grid;
    const float O[3] = { o.x, o.y, o.z }, D[3] = { dir.x, dir.y, dir.z };
    const long stride[3] = { 1, g->gdim[0], (long)g->gdim[0] * g->gdim[1] };
    float inv[3], tMax[3], tDelta[3];
    int left[3], near[3], far[3];       // left: the cells to the grid's edge along the ray
    long move[3], c = 0;
    for (int a = 0; a < 3; a++) {
        inv[a] = fabsf(D[a]) > 1e-12f ? 1.0f / D[a] : (D[a] < 0.0f ? -1e12f : 1e12f);
        float f = (O[a] - g->gmin[a]) / g->cell;
        int cell = (int)floorf(f);
        if (cell < 0 || cell >= g->gdim[a]) return INFINITY;
        const bool up = D[a] >= 0.0f;
        float edge = g->gmin[a] + (float)(cell + up) * g->cell;
        tMax[a] = (edge - O[a]) * inv[a];
        tDelta[a] = g->cell * fabsf(inv[a]);
        left[a] = up ? g->gdim[a] - 1 - cell : cell;
        move[a] = up ? stride[a] : -stride[a];
        near[a] = inv[a] < 0.0f ? a + 3 : a;
        far[a] = inv[a] < 0.0f ? a : a + 3;
        c += (long)cell * stride[a];
    }
    float best = INFINITY;
    for (;;) {
        int empty = g->empty[c];
        if (empty == 0) {
            for (uint32_t k = g->blockStart[c]; k < g->blockStart[c + 1]; k++) {
                float t = SkyRayBlock(&g->blocks[k], O, inv, near, far);
                if (t < best) best = t;
                if (any && best <= maxT) return best;
            }
            if (g->turnedStart)
                for (uint32_t k = g->turnedStart[c]; k < g->turnedStart[c + 1]; k++) {
                    float t = SkyRayTurned(TurnedOf(J->d, g->turned[k]), o, dir);
                    if (t < best) best = t;
                }
            empty = 1;
        }
        // To the next cell; from an empty one, as many cells on as are surely empty too
        for (; empty > 0; empty--) {
            int a = tMax[0] < tMax[1] ? (tMax[0] < tMax[2] ? 0 : 2) : (tMax[1] < tMax[2] ? 1 : 2);
            float tExit = tMax[a];
            if (best <= maxT && (any || best <= tExit)) return best;
            if (tExit > maxT || left[a] == 0) return INFINITY;
            left[a]--;
            c += move[a];
            tMax[a] += tDelta[a];
        }
    }
}

// The voxel holding world point q, or -1 outside the volume
static long SkyVoxelAt(const SkyJob *J, Vector3 q)
{
    const float Q[3] = { q.x, q.y, q.z };
    long idx = 0, stride = 1;
    for (int a = 0; a < 3; a++) {
        float f = floorf((Q[a] - J->rmin[a]) / J->voxel);
        if (!(f >= 0.0f) || f >= (float)J->dim[a]) return -1;
        idx += (long)f * stride;
        stride *= J->dim[a];
    }
    return idx;
}

// Voxel (x, y, z) of the job's pass (only for voxels near a box, outside every box)
static unsigned char SkyVoxel(const SkyJob *J, int x, int y, int z, size_t idx)
{
    Vector3 c = { J->rmin[0] + ((float)x + 0.5f) * J->voxel, J->rmin[1] + ((float)y + 0.5f) * J->voxel,
                  J->rmin[2] + ((float)z + 0.5f) * J->voxel };
    // this voxel's turn of the ray sets about the vertical (a hash of its index)
    uint32_t h = (uint32_t)idx * 2654435761u;
    h ^= h >> 15;
    float ang = (float)(h & 0xffff) * (2.0f * PI / 65536.0f), cs = cosf(ang), sn = sinf(ang);
    if (J->pass == 1) {
        int open = 0;
        for (int r = 0; r < SKY_UP_RAYS; r++) {
            Vector3 v = J->upDir[r], dir = { v.x * cs - v.z * sn, v.y, v.x * sn + v.z * cs };
            if (SkyRay(J, c, dir, SKY_RAY_LENGTH, true) == INFINITY) open++;
        }
        return (unsigned char)((open * 255 + SKY_UP_RAYS / 2) / SKY_UP_RAYS);
    }
    int sum = 0;
    for (int r = 0; r < SKY_ALL_RAYS; r++) {
        Vector3 v = J->allDir[r], dir = { v.x * cs - v.z * sn, v.y, v.x * sn + v.z * cs };
        float t = SkyRay(J, c, dir, SKY_BOUNCE_LENGTH, false);
        if (t == INFINITY) { sum += 255; continue; }
        // the surface's own sky: the voxel half a voxel back from the hit, on the ray's side
        long q = SkyVoxelAt(J, Vector3Add(c, Vector3Scale(dir, fmaxf(t - 0.5f * J->voxel, 0.0f))));
        sum += q < 0 ? 255 : J->up[q];
    }
    return (unsigned char)((sum + SKY_ALL_RAYS / 2) / SKY_ALL_RAYS);
}

// The part [*t0, *t1] (in units of the segment, within [0, 1]) of the segment o + t * dir, t in [0, 1],
// that lies inside box i; false when none, or none of positive length (a segment that only runs along
// a face, or touches one, is not cut: a floor whose top is level with a row of voxel centres doesn't
// cut the segments between them)
static bool SkySegmentBox(const R3D_BoxList *d, int i, Vector3 o, Vector3 dir, float *t0, float *t1)
{
    const float3 bmn3 = Vector3ToFloatV(d->bounds[i].min), bmx3 = Vector3ToFloatV(d->bounds[i].max);
    const float *bmn = bmn3.v, *bmx = bmx3.v;
    float O[3] = { o.x, o.y, o.z }, D[3] = { dir.x, dir.y, dir.z }, lo[3], hi[3];
    const R3D_TurnedBox *T = TurnedOf(d, i);
    if (T) {
        Vector3 rel = Vector3Subtract(o, T->center);
        for (int a = 0; a < 3; a++) {
            O[a] = Vector3DotProduct(rel, T->axis[a]);
            D[a] = Vector3DotProduct(dir, T->axis[a]);
            hi[a] = Vector3ToFloatV(T->size).v[a] * 0.5f;
            lo[a] = -hi[a];
        }
        bmn = lo;
        bmx = hi;
    }
    float b0 = 0.0f, b1 = 1.0f;
    for (int a = 0; a < 3; a++) {
        if (fabsf(D[a]) < 1e-9f) {
            if (!(O[a] > bmn[a] && O[a] < bmx[a])) return false;   // parallel: strictly inside, or not cut
            continue;
        }
        float a1 = (bmn[a] - O[a]) / D[a], a2 = (bmx[a] - O[a]) / D[a];
        if (a1 > a2) { float t = a1; a1 = a2; a2 = t; }
        b0 = fmaxf(b0, a1);
        b1 = fminf(b1, a2);
    }
    if (!(b1 - b0 > 1e-5f)) return false;
    *t0 = b0;
    *t1 = b1;
    return true;
}

// Voxel (x, y, z)'s edge word (pass 3): per axis a (5 bits at 5 * a) where the boxes cut the segment from
// its centre to the centre of its +a neighbour: 0 = not cut, else k = 1 + floor(31 * m) (at most 31),
// m the middle of the cut part (from the first entry to the last exit). The ambient pass leaves out of
// its trilinear read the voxels a box separates from the point it reads (R3D patch 53), so a wall or a
// ceiling thinner than a voxel that lies between two rows of voxel centres doesn't blend the other
// side's sky into the room (no voxel centre is inside it, so SkyFillSolid can't help there)
static uint16_t SkyEdges(const SkyJob *J, int x, int y, int z)
{
    const int at[3] = { x, y, z };
    const float c[3] = { J->rmin[0] + ((float)x + 0.5f) * J->voxel, J->rmin[1] + ((float)y + 0.5f) * J->voxel,
                         J->rmin[2] + ((float)z + 0.5f) * J->voxel };
    const SkyGrid *g = &J->grid;
    uint16_t word = 0;
    for (int a = 0; a < 3; a++) {
        if (at[a] + 1 >= J->dim[a]) continue;
        float e[3] = { c[0], c[1], c[2] };
        e[a] += J->voxel;
        BoundingBox seg = { { c[0], c[1], c[2] }, { e[0], e[1], e[2] } };
        int lo[3], hi[3];
        if (!SkyGridRange(g, &seg, lo, hi)) continue;
        float dirv[3] = { 0 };
        dirv[a] = J->voxel;
        Vector3 o = { c[0], c[1], c[2] }, dir = { dirv[0], dirv[1], dirv[2] };
        float first = INFINITY, last = -INFINITY;
        for (int cz = lo[2]; cz <= hi[2]; cz++)
            for (int cy = lo[1]; cy <= hi[1]; cy++)
                for (int cx = lo[0]; cx <= hi[0]; cx++) {
                    size_t cell = ((size_t)cz * g->gdim[1] + cy) * g->gdim[0] + cx;
                    for (uint32_t k = g->start[cell]; k < g->start[cell + 1]; k++) {
                        float t0, t1;
                        if (!SkySegmentBox(J->d, g->boxes[k], o, dir, &t0, &t1)) continue;
                        first = fminf(first, t0);
                        last = fmaxf(last, t1);
                    }
                }
        if (first > last) continue;
        int q = 1 + (int)(31.0f * 0.5f * (first + last));
        word |= (uint16_t)((q > 31 ? 31 : q) << (5 * a));
    }
    return word;
}

// Takes z slices until none is left: each voxel near a box and outside every box gets its value
// (pass 3: each voxel within a voxel of a box, inside or out, its edge word)
static void SkyDistances(SkyJob *J);

static bool SkyCancelled(const SkyJob *J) { return J->cancel && atomic_load(J->cancel); }

static void SkyWork(SkyJob *J)
{
    if (J->pass == 0) {
        SkyDistances(J);
        return;
    }
    unsigned char *dst = J->pass == 1 ? J->up : J->out;
    for (;;) {
        int z = atomic_fetch_add(&J->next, 1);
        if (z >= J->dim[2] || SkyCancelled(J)) return;
        if (J->pass == 3) {
            for (int y = 0; y < J->dim[1]; y++)
                for (int x = 0; x < J->dim[0]; x++) {
                    size_t idx = ((size_t)z * J->dim[1] + y) * J->dim[0] + x;
                    // (a box that cuts a segment of length voxel from the centre is within voxel of it)
                    J->edge[idx] = J->dist[idx] <= J->voxel * 1.001f ? SkyEdges(J, x, y, z) : 0;
                }
            continue;
        }
        for (int y = 0; y < J->dim[1]; y++)
            for (int x = 0; x < J->dim[0]; x++) {
                size_t idx = ((size_t)z * J->dim[1] + y) * J->dim[0] + x;
                float e = J->dist[idx];
                if (e <= 0.0f) continue;                    // inside a box: filled afterwards
                if (e > J->band) dst[idx] = 255;
                else if (J->pass == 2 && J->up[idx] >= SKY_OPEN) dst[idx] = J->up[idx];   // (open: the bounce
                                                                                       //  changes little)
                else dst[idx] = SkyVoxel(J, x, y, z, idx);
            }
    }
}

static int SkyThread(void *arg)
{
    SkyWork(arg);
    return 0;
}

// Pass 0: the signed distance to the boxes, as the occlusion volume has it (within R3D_BOX_DISTANCE_MAX of a box),
// SKY_SLAB z slices at a time. A voxel's value doesn't depend on the slab it is worked out in (AoSplatBox)
static void SkyDistances(SkyJob *J)
{
    const size_t slice = (size_t)J->dim[0] * J->dim[1];
    float *axis = malloc(sizeof(float) * (J->dim[0] + J->dim[1] + SKY_SLAB));
    if (!axis) return;                          // (the other threads do it, or the caller sees slices left)
    for (;;) {
        int z = atomic_fetch_add(&J->next, SKY_SLAB);
        if (z >= J->dim[2] || SkyCancelled(J)) break;
        const int lo[3] = { 0, 0, z }, dim[3] = { J->dim[0], J->dim[1], J->dim[2] - z < SKY_SLAB ? J->dim[2] - z : SKY_SLAB };
        const float zmin = J->rmin[2] + (float)(z - 1) * J->voxel - R3D_BOX_DISTANCE_MAX;
        const float zmax = J->rmin[2] + (float)(z + dim[2] + 1) * J->voxel + R3D_BOX_DISTANCE_MAX;
        float *dist = J->dist + (size_t)z * slice;
        for (size_t i = 0; i < slice * dim[2]; i++) dist[i] = R3D_BOX_DISTANCE_MAX;
        for (int b = 0; b < J->d->count; b++)
            if (J->d->bounds[b].max.z >= zmin && J->d->bounds[b].min.z <= zmax)
                AoSplat(J->d, b, J->rmin, J->voxel, lo, dim, dist, axis);
        atomic_fetch_add(&J->done, dim[2]);
    }
    free(axis);
}

// One pass over the volume on up to SKY_THREADS threads
static void SkyPass(SkyJob *J, int pass)
{
    J->pass = pass;
    atomic_store(&J->next, 0);
    thrd_t thread[SKY_THREADS - 1];
    int threads = 0;
    while (threads < SKY_THREADS - 1 && J->dim[2] > (threads + 1) * 2 && thrd_create(&thread[threads], SkyThread, J) == thrd_success)
        threads++;
    SkyWork(J);
    for (int t = 0; t < threads; t++) thrd_join(thread[t], NULL);
}

// The voxels inside a box (dist <= 0) of g: the darkest of their free face neighbours (0 without any), so
// the trilinear filter at a surface blends only values of free space. The darkest, not the mean: a wall
// thinner than a voxel is one solid voxel between the open street and a closed room, and the mean put
// half the street's sky into it, which the room's ceiling and floor beside the wall read (a lit strip
// along every edge) and pass 2 bounced into the room. The darker side is the one that reads it most
// (outdoors anything from skyLight.full up keeps all the ambient light, so the blend barely shows there).
// Second step (2026-12-20): a solid voxel that has free neighbours takes the darkest of its solid
// neighbours that have some too. A wall corner (the voxel where two thin walls meet, its free face
// neighbours all on the street side) was the one voxel left with the street's sky, and the ceiling of
// the room beside the corner read it as a lit patch (the voxels deep inside a mass have none, so a
// thick block doesn't darken its faces).
// scratch: a copy of g's size
static void SkyFillSolid(const SkyJob *J, unsigned char *g, unsigned char *scratch)
{
    size_t count = (size_t)J->dim[0] * J->dim[1] * J->dim[2];
    unsigned char *has = calloc(count, 1);     // solid voxels with a free face neighbour (NULL: skip the second step)
    memcpy(scratch, g, count);
    const long step[3] = { 1, J->dim[0], (long)J->dim[0] * J->dim[1] };
    for (int z = 0; z < J->dim[2]; z++)
        for (int y = 0; y < J->dim[1]; y++)
            for (int x = 0; x < J->dim[0]; x++) {
                size_t idx = ((size_t)z * J->dim[1] + y) * J->dim[0] + x;
                if (J->dist[idx] > 0.0f) continue;
                const int at[3] = { x, y, z };
                int darkest = 255, n = 0;
                for (int a = 0; a < 3; a++)
                    for (int s = -1; s <= 1; s += 2) {
                        int c = at[a] + s;
                        if (c < 0 || c >= J->dim[a]) continue;
                        size_t q = (size_t)((long)idx + s * step[a]);
                        if (J->dist[q] <= 0.0f) continue;
                        if (scratch[q] < darkest) darkest = scratch[q];
                        n++;
                    }
                g[idx] = (unsigned char)(n ? darkest : 0);
                if (has && n) has[idx] = 1;
            }
    if (!has) return;
    memcpy(scratch, g, count);
    for (int z = 0; z < J->dim[2]; z++)
        for (int y = 0; y < J->dim[1]; y++)
            for (int x = 0; x < J->dim[0]; x++) {
                size_t idx = ((size_t)z * J->dim[1] + y) * J->dim[0] + x;
                if (!has[idx]) continue;
                const int at[3] = { x, y, z };
                for (int a = 0; a < 3; a++)
                    for (int s = -1; s <= 1; s += 2) {
                        int c = at[a] + s;
                        if (c < 0 || c >= J->dim[a]) continue;
                        size_t q = (size_t)((long)idx + s * step[a]);
                        if (has[q] && scratch[q] < g[idx]) g[idx] = scratch[q];
                    }
            }
    free(has);
}

// The fingerprint of everything the bake reads: the volume's place and size, and every box it sees. Two
// equal fingerprints mean the same volume. Never 0
unsigned long long R3D_GetSkyVolumeKey(const R3D_BoxList *d, BoundingBox region, const int dim[3], float voxel)
{
    const int version = SKY_BAKE_VERSION;
    unsigned long long h = Hash(HASH_START, &version, sizeof(version));
    h = Hash(h, &region, sizeof(region));
    h = Hash(h, dim, 3 * sizeof(int));
    h = Hash(h, &voxel, sizeof(voxel));
    for (int b = 0; b < d->count; b++) {
        if (LeftOut(d, b)) continue;
        h = Hash(h, &d->bounds[b], sizeof(BoundingBox));
        const R3D_TurnedBox *T = TurnedOf(d, b);
        if (!T) continue;
        h = Hash(h, &T->center, sizeof(T->center));
        h = Hash(h, &T->size, sizeof(T->size));
        h = Hash(h, T->axis, sizeof(T->axis));
    }
    return h ? h : 1;
}

// Packing, for a file that stores a volume: each byte is compared with the one `stride` (a z slice) before it, 0 in the
// first slice; the file alternates between a count of equal bytes and a count of others followed by them
// (counts: 7 bits a byte, the lowest first, the top bit set while more follow).

// Unpacks size bytes at src into the n bytes of dst. False when they aren't exactly such a packing
bool R3D_UnpackVolume(const unsigned char *src, size_t size, unsigned char *dst, size_t n, size_t stride)
{
    size_t r = 0, q = 0;
    while (q < n) {
        for (int part = 0; part < 2; part++) {
            size_t run = 0;
            for (int shift = 0;; shift += 7) {
                if (r >= size || shift > 28) return false;
                run |= (size_t)(src[r] & 127) << shift;
                if (!(src[r++] & 128)) break;
            }
            if (run > n - q) return false;
            if (part == 1) {
                if (run > size - r) return false;
                memcpy(dst + q, src + r, run);
                r += run;
                q += run;
                continue;
            }
            for (size_t end = q + run; q < end;) {
                size_t step = end - q;
                if (q < stride) {
                    if (step > stride - q) step = stride - q;
                    memset(dst + q, 0, step);
                } else {
                    if (step > stride) step = stride;
                    memcpy(dst + q, dst + q - stride, step);
                }
                q += step;
            }
        }
    }
    return r == size;
}

// Appends a count to the packed bytes (see R3D_UnpackVolume)
static size_t PutCount(unsigned char *b, size_t n)
{
    size_t k = 0;
    for (; n > 127; n >>= 7) b[k++] = (unsigned char)(n | 128);
    b[k++] = (unsigned char)n;
    return k;
}

// Room for `more` bytes after the n in *b (capacity *cap)
static bool Room(unsigned char **b, size_t *cap, size_t n, size_t more)
{
    if (n + more <= *cap) return true;
    size_t to = *cap ? *cap : 4096;
    while (to < n + more) to *= 2;
    unsigned char *q = realloc(*b, to);
    if (!q) return false;
    *b = q;
    *cap = to;
    return true;
}

unsigned char *R3D_PackVolume(const unsigned char *a, size_t n, size_t stride, size_t *size)
{
    unsigned char *b = NULL;
    size_t cap = 0, k = 0;
    if (!Room(&b, &cap, 0, 1)) return NULL;
#define SAME(i) (a[i] == ((i) >= stride ? a[(i) - stride] : 0))
    for (size_t i = 0; i < n;) {
        size_t s = i;
        while (i < n && SAME(i)) i++;
        if (!Room(&b, &cap, k, 10)) { free(b); return NULL; }
        k += PutCount(b + k, i - s);
        // The others: up to four equal ones in a row (fewer cost more to count than to repeat)
        s = i;
        while (i < n && !(SAME(i) && (i + 3 >= n || (SAME(i + 1) && SAME(i + 2) && SAME(i + 3))))) i++;
        if (!Room(&b, &cap, k, 10 + (i - s))) { free(b); return NULL; }
        k += PutCount(b + k, i - s);
        memcpy(b + k, a + s, i - s);
        k += i - s;
    }
#undef SAME
    *size = k;
    return b;
}

// The sky-visibility volume of d's boxes over region (dim voxels of size voxel): each voxel's value into
// out, its edge word into edge. False when out of memory (logged) or when *cancel (may be NULL) was set
static bool SkyBake(const R3D_BoxList *d, BoundingBox region, const int dim[3], float voxel, unsigned char *out, uint16_t *edge,
                    atomic_bool *cancel)
{
    double t0 = GetTime();
    size_t count = (size_t)dim[0] * dim[1] * dim[2];
    float *dist = malloc(count * sizeof(float));
    unsigned char *up = malloc(count);
    if (!dist || !up) {
        free(dist); free(up);
        TraceLog(LOG_WARNING, "R3D: sky light volume: out of memory (%d x %d x %d)", dim[0], dim[1], dim[2]);
        return false;
    }
    SkyJob J = { .d = d, .cancel = cancel, .dist = dist, .up = up, .out = out, .edge = edge, .voxel = voxel,
                 .band = fminf(SKY_BAND * voxel, R3D_BOX_DISTANCE_MAX * 0.99f) };
    memcpy(J.rmin, &region.min, sizeof(J.rmin));
    memcpy(J.dim, dim, sizeof(J.dim));
    // Fibonacci sets: cosine-weighted over the upper hemisphere, and even over the sphere
    const float golden = PI * (3.0f - sqrtf(5.0f));
    for (int k = 0; k < SKY_UP_RAYS; k++) {
        float u = ((float)k + 0.5f) / SKY_UP_RAYS, r = sqrtf(u), phi = (float)k * golden;
        J.upDir[k] = (Vector3){ r * cosf(phi), sqrtf(1.0f - u), r * sinf(phi) };
    }
    for (int k = 0; k < SKY_ALL_RAYS; k++) {
        float y = 1.0f - 2.0f * ((float)k + 0.5f) / SKY_ALL_RAYS, r = sqrtf(fmaxf(0.0f, 1.0f - y * y)), phi = (float)k * golden;
        J.allDir[k] = (Vector3){ r * cosf(phi), y, r * sinf(phi) };
    }
    atomic_init(&J.next, 0);
    atomic_init(&J.done, 0);
    SkyPass(&J, 0);
    double tDist = GetTime();
    if (atomic_load(&J.done) < dim[2] || !SkyGridBuild(&J.grid, d, region, voxel)) {
        free(dist); free(up);
        if (!SkyCancelled(&J)) TraceLog(LOG_WARNING, "R3D: sky light volume: out of memory (box grid)");
        return false;
    }
    memset(up, 0, count);
    memset(out, 0, count);
    double tGrid = GetTime();
    SkyPass(&J, 1);
    double t1 = GetTime();
    SkyFillSolid(&J, up, out);      // (out as scratch: pass 2 writes every free voxel of it)
    SkyPass(&J, 2);
    TraceLog(LOG_DEBUG, "R3D: sky light volume: distances %.0f ms, grid %.0f ms, pass 1 %.0f ms, pass 2 %.0f ms",
             (tDist - t0) * 1000.0, (tGrid - tDist) * 1000.0, (t1 - tGrid) * 1000.0, (GetTime() - t1) * 1000.0);
    SkyFillSolid(&J, out, up);
    SkyPass(&J, 3);
    SkyGridFree(&J.grid);
    free(dist); free(up);
    return !SkyCancelled(&J);
}

bool R3D_BakeSkyVolume(const R3D_BoxList *d, BoundingBox region, const int dim[3], float voxel, unsigned char *out, uint16_t *edge)
{
    return SkyBake(d, region, dim, voxel, out, edge, NULL);
}

// A bake on a thread of its own. `d` is a copy of the boxes (the caller goes on with its own meanwhile)
struct R3D_SkyBakeAhead {
    R3D_BoxList d;
    BoundingBox region;
    int dim[3];
    float voxel;
    unsigned long long key;                 // of the copy
    unsigned char *out;
    uint16_t *edge;
    bool ok;
    atomic_bool cancel;
    thrd_t thread;
};

static int AheadThread(void *arg)
{
    R3D_SkyBakeAhead *A = arg;
    A->key = R3D_GetSkyVolumeKey(&A->d, A->region, A->dim, A->voxel);
    A->ok = SkyBake(&A->d, A->region, A->dim, A->voxel, A->out, A->edge, &A->cancel);
    return 0;
}

static void AheadFree(R3D_SkyBakeAhead *A)
{
    free((void *)A->d.bounds);
    free((void *)A->d.turnedOf);
    free((void *)A->d.turned);
    free((void *)A->d.moving);
    free((void *)A->d.absent);
    free(A->out);
    free(A->edge);
    free(A);
}

// n bytes at p copied (NULL for none). *ok: false when out of memory
static void *Copy(const void *p, size_t n, bool *ok)
{
    void *q = p && n ? malloc(n) : NULL;
    if (q) memcpy(q, p, n);
    else if (p && n) *ok = false;
    return q;
}

R3D_SkyBakeAhead *R3D_StartSkyBake(const R3D_BoxList *d, BoundingBox region, const int dim[3], float voxel)
{
    R3D_SkyBakeAhead *A = calloc(1, sizeof(*A));
    if (!A) return NULL;
    A->voxel = voxel;
    A->region = region;
    memcpy(A->dim, dim, sizeof(A->dim));
    const size_t count = (size_t)dim[0] * dim[1] * dim[2], boxes = (size_t)d->count;
    bool ok = true;
    A->d.count = d->count;
    A->d.turnedCount = d->turnedCount;
    A->d.bounds = Copy(d->bounds, boxes * sizeof(*d->bounds), &ok);
    A->d.turnedOf = Copy(d->turnedOf, boxes * sizeof(*d->turnedOf), &ok);
    A->d.turned = Copy(d->turned, (size_t)d->turnedCount * sizeof(*d->turned), &ok);
    A->d.moving = Copy(d->moving, boxes, &ok);
    A->d.absent = Copy(d->absent, boxes, &ok);
    A->out = malloc(count);
    A->edge = malloc(count * sizeof(uint16_t));
    atomic_init(&A->cancel, false);
    if (ok && A->out && A->edge && thrd_create(&A->thread, AheadThread, A) == thrd_success) return A;
    AheadFree(A);
    return NULL;
}

void R3D_DropSkyBake(R3D_SkyBakeAhead *A)
{
    if (!A) return;
    atomic_store(&A->cancel, true);
    thrd_join(A->thread, NULL);
    AheadFree(A);
}

bool R3D_TakeSkyBake(R3D_SkyBakeAhead *A, unsigned long long key, unsigned char **out, uint16_t **edge)
{
    if (!A) return false;
    thrd_join(A->thread, NULL);
    bool ok = A->ok && A->key == key;
    if (ok) {
        free(*out);
        free(*edge);
        *out = A->out;
        *edge = A->edge;
        A->out = NULL;
        A->edge = NULL;
    }
    AheadFree(A);
    return ok;
}
