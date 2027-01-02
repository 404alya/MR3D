/* r3d_texture_streamer.c -- R3D Texture Streamer
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_texture_streamer.h>
#include <r3d/r3d_texture.h>
#include <r3d/r3d_vertex.h>
#include <raymath.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "./common/r3d_box_list.h"
#include "./common/r3d_work.h"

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


#define JOB_BYTES       (4 << 20)   // of an upload, a frame at most one (one larger texture alone)
#define JOBS            2
#define JOB_KEEP        (24 << 20)  // the size a staging buffer keeps: a texture of 4096 x 4096 with its levels
#define SYNC_BYTES      (64 << 20)  // read at a time when everything is loaded at once
#define MARGIN          0.98f       // of a density: what the graphics card's rounding may add
#define LEVELS_MAX      16

typedef struct { Texture2D texture; int width, height, levels, first; bool color, solid; void *owner; int index; } TexItem;
typedef struct { unsigned int id; int item; } TexName;

// New levels for a texture: from `first` on, at `at` in the buffer
typedef struct { int item, first; size_t at; bool ok; } TexPart;

enum { TEX_FREE = 0, TEX_READING, TEX_READ, TEX_UPLOADED };     // TEX_UPLOADED: the graphics card may still read it

typedef struct {
    int state;                          // (the worker's: under the lock)
    R3D_StagingBuffer buffer;
    unsigned char *to;
    TexPart *parts;
    int count, cap;
} TexJob;

struct R3D_TextureStreamer {
    R3D_TextureStreamerCalls calls;
    R3D_TextureStream s;
    TexItem *items;                     // per texture of s
    int itemCap;
    TexName *names;                     // sorted by id
    int nameCap;
    bool sorted;
    TexPart *parts;                     // of a load of everything at once
    int partCount, partCap;
    bool known;                         // a round is complete for `seen`
    R3D_TextureStreamCamera round, seen;
    R3D_TextureStreamChange carry;      // a change that didn't fit into the last job
    bool carried;
    TexJob job[JOBS];                   // used in turn
    int fill, take;                     // the next one to fill, to upload
    thrd_t thread;
    mtx_t lock;
    cnd_t work, done;
    bool running, stop;
};

static bool Reserve(void **array, int *cap, int need, size_t size)
{
    if (need <= *cap) return true;
    int grow = *cap > 0 ? 2 * *cap : 64;
    while (grow < need) grow *= 2;
    void *p = realloc(*array, size * (size_t)grow);
    if (!p) return false;
    *array = p;
    *cap = grow;
    return true;
}

// The bytes of a texture's levels from `first` to the smallest. In one piece the smallest comes first: level l begins
// at RangeSize(l + 1)
static size_t RangeSize(const TexItem *I, int first)
{
    size_t size = 0;
    for (int l = first; l < I->levels; l++) {
        size_t w = (size_t)(I->width >> l > 1 ? I->width >> l : 1), h = (size_t)(I->height >> l > 1 ? I->height >> l : 1);
        size += (w + 3) / 4 * ((h + 3) / 4) * 16;
    }
    return size;
}

static bool TexRead(const R3D_TextureStreamer *t, const TexPart *P, unsigned char *to)
{
    const TexItem *I = &t->items[P->item];
    return t->calls.read(t->calls.ctx, I->owner, I->index, P->first, to + P->at);
}

static void TexFail(R3D_TextureStreamer *t, int item)
{
    R3D_FailTextureStreamChange(&t->s, item, t->items[item].first);
}

static int TexThread(void *arg)
{
    R3D_TextureStreamer *t = arg;
    int next = 0;
    mtx_lock(&t->lock);
    while (!t->stop) {
        TexJob *J = &t->job[next];
        if (J->state != TEX_READING) {
            cnd_wait(&t->work, &t->lock);
            continue;
        }
        mtx_unlock(&t->lock);
        for (int i = 0; i < J->count; i++) J->parts[i].ok = TexRead(t, &J->parts[i], J->to);
        mtx_lock(&t->lock);
        J->state = TEX_READ;
        next = (next + 1) % JOBS;
        cnd_signal(&t->done);
    }
    mtx_unlock(&t->lock);
    return 0;
}

static bool TexStart(R3D_TextureStreamer *t)
{
    if (t->running) return true;
    t->stop = false;
    t->fill = t->take = 0;
    mtx_init(&t->lock, mtx_plain);
    cnd_init(&t->work);
    cnd_init(&t->done);
    t->running = thrd_create(&t->thread, TexThread, t) == thrd_success;
    if (!t->running) {
        mtx_destroy(&t->lock);
        cnd_destroy(&t->work);
        cnd_destroy(&t->done);
    }
    return t->running;
}

R3D_TextureStreamer *R3D_LoadTextureStreamer(R3D_TextureStreamerCalls calls)
{
    R3D_TextureStreamer *t = calloc(1, sizeof(R3D_TextureStreamer));
    if (t) t->calls = calls;
    return t;
}

void R3D_ClearTextureStreamer(R3D_TextureStreamer *t)
{
    if (t->running) {
        mtx_lock(&t->lock);
        t->stop = true;
        cnd_signal(&t->work);
        mtx_unlock(&t->lock);
        thrd_join(t->thread, NULL);
        mtx_destroy(&t->lock);
        cnd_destroy(&t->work);
        cnd_destroy(&t->done);
        t->running = false;
    }
    for (int k = 0; k < JOBS; k++) {
        R3D_UnloadStagingBuffer(&t->job[k].buffer);
        t->job[k].state = TEX_FREE;
        t->job[k].count = 0;
    }
    R3D_FreeTextureStream(&t->s);
    t->known = t->carried = t->sorted = false;
}

void R3D_UnloadTextureStreamer(R3D_TextureStreamer *t)
{
    if (!t) return;
    R3D_ClearTextureStreamer(t);
    for (int k = 0; k < JOBS; k++) free(t->job[k].parts);
    free(t->items);
    free(t->names);
    free(t->parts);
    free(t);
}

const R3D_TextureStream *R3D_GetTextureStreamerState(const R3D_TextureStreamer *t) { return &t->s; }

void *R3D_GetStreamedTextureOwner(const R3D_TextureStreamer *t, int texture) { return t->items[texture].owner; }

bool R3D_AddStreamedTexture(R3D_TextureStreamer *t, const R3D_StreamedTexture *x)
{
    int n = t->s.textureCount;
    if (x->levels > LEVELS_MAX) return false;
    if (!Reserve((void **)&t->items, &t->itemCap, n + 1, sizeof(TexItem)) || !Reserve((void **)&t->names, &t->nameCap, n + 1, sizeof(TexName)))
        return false;
    t->items[n] = (TexItem){ x->texture, x->width, x->height, x->levels, x->first, x->color, x->solid, x->owner, x->index };
    t->names[n] = (TexName){ x->texture.id, n };
    t->sorted = false;
    if (R3D_AddTextureStreamEntry(&t->s, x->width, x->height, x->levels, x->first) != n) return false;
    if (x->whole) R3D_KeepTextureStreamWhole(&t->s, n, 1);
    return true;
}

static int CompareTexNames(const void *pa, const void *pb)
{
    const TexName *a = pa, *b = pb;
    return a->id < b->id ? -1 : a->id > b->id;
}

// The stream's texture with this name, -1: none
static int TexOf(R3D_TextureStreamer *t, unsigned int id)
{
    if (!t->sorted && t->s.textureCount > 0) qsort(t->names, (size_t)t->s.textureCount, sizeof(TexName), CompareTexNames);
    t->sorted = true;
    const TexName key = { .id = id };
    const TexName *n = id && t->s.textureCount > 0 ? bsearch(&key, t->names, (size_t)t->s.textureCount, sizeof(TexName), CompareTexNames) : NULL;
    return n ? n->item : -1;
}

void R3D_KeepStreamedTexture(R3D_TextureStreamer *t, unsigned int id)
{
    int i = TexOf(t, id);
    if (i >= 0) R3D_KeepTextureStreamWhole(&t->s, i, 1);
}

void R3D_KeepStreamedMaterial(R3D_TextureStreamer *t, const R3D_Material *m)
{
    R3D_KeepStreamedTexture(t, m->albedo.texture.id);
    R3D_KeepStreamedTexture(t, m->normal.texture.id);
    R3D_KeepStreamedTexture(t, m->orm.texture.id);
    R3D_KeepStreamedTexture(t, m->emission.texture.id);
}

bool R3D_UseStreamedMaterial(R3D_TextureStreamer *t, const R3D_Material *m, BoundingBox bounds, float uvDensity)
{
    if (m->shader || m->billboardMode != R3D_BILLBOARD_DISABLED) {
        R3D_KeepStreamedMaterial(t, m);
        return true;
    }
    const unsigned int id[4] = { m->albedo.texture.id, m->normal.texture.id, m->orm.texture.id, m->emission.texture.id };
    for (int k = 0; k < 4; k++) {
        int i = TexOf(t, id[k]);
        if (i < 0) continue;
        const TexItem *I = &t->items[i];
        if (k == 0 && !I->solid && m->alphaCutoff > 0.0f) {
            R3D_KeepTextureStreamWhole(&t->s, i, 1);
            continue;
        }
        // (a level is chosen by the longer of the pixel's two sides in the texture: at least 1 / sqrt(2) of its diagonal)
        float texels = fminf((float)I->width * fabsf(m->uvScale.x), (float)I->height * fabsf(m->uvScale.y));
        if (!R3D_AddTextureStreamUser(&t->s, i, bounds, uvDensity * texels * MARGIN * 0.70710678f)) return false;
    }
    return true;
}

// Per face of the unit cube `md` and axis: how much its texture coordinates change over the cube's side
static void TexCubeFaces(const R3D_MeshData *md, float change[6][3])
{
    memset(change, 0, sizeof(float) * 18);
    for (int f = 0; f < 6; f++)
        for (int i = 0; i < 4; i++)
            for (int j = i + 1; j < 4; j++) {
                const R3D_Vertex *a = &md->vertices[4 * f + i], *b = &md->vertices[4 * f + j];
                Vector3 to = Vector3Subtract(b->position, a->position);
                Vector2 u = R3D_UnpackTexCoord(a->texcoord), w = R3D_UnpackTexCoord(b->texcoord);
                float side[3] = { fabsf(to.x), fabsf(to.y), fabsf(to.z) };
                for (int k = 0; k < 3; k++)
                    if (side[k] > 0.5f && side[(k + 1) % 3] < 0.5f && side[(k + 2) % 3] < 0.5f)
                        change[f][k] = fmaxf(fabsf(w.x - u.x), fabsf(w.y - u.y));
            }
}

bool R3D_UseStreamedBoxes(R3D_TextureStreamer *t, const R3D_Material *M, const R3D_BoxList *d, const int *which, int count,
                          const R3D_MeshData *cube, bool apart)
{
    if (TexOf(t, M->albedo.texture.id) < 0 && TexOf(t, M->normal.texture.id) < 0 && TexOf(t, M->orm.texture.id) < 0 &&
        TexOf(t, M->emission.texture.id) < 0) return true;
    float change[6][3];
    TexCubeFaces(cube, change);
    enum { KINDS = 8 };
    struct { BoundingBox bounds; float density; int step; } near[KINDS];
    int nearCount = 0;
    for (int k = 0; k < count; k++) {
        int b = which[k];
        const R3D_TurnedBox *turned = TurnedOf(d, b);
        float3 s = Vector3ToFloatV(turned ? turned->size : Vector3Subtract(d->bounds[b].max, d->bounds[b].min));
        float density = INFINITY;
        for (int f = 0; f < 6; f++) {
            float most = 0.0f;
            for (int a = 0; a < 3; a++) if (change[f][a] > 0.0f) most = fmaxf(most, change[f][a] / s.v[a]);
            density = fminf(density, most);
        }
        if (apart) {
            if (!R3D_UseStreamedMaterial(t, M, d->bounds[b], density)) return false;
            continue;
        }
        int step = density > 0.0f ? (int)Clamp(floorf(log2f(density)), -100.0f, 100.0f) : -101, n = 0;
        while (n < nearCount && near[n].step != step) n++;
        if (n == nearCount && n == KINDS) n--;          // (more kinds than places: the last takes them)
        else if (n == nearCount) {
            near[nearCount].bounds = d->bounds[b];
            near[nearCount].density = density;
            near[nearCount++].step = step;
        }
        near[n].bounds.min = Vector3Min(near[n].bounds.min, d->bounds[b].min);
        near[n].bounds.max = Vector3Max(near[n].bounds.max, d->bounds[b].max);
        near[n].density = fminf(near[n].density, density);
    }
    for (int n = 0; n < nearCount; n++) if (!R3D_UseStreamedMaterial(t, M, near[n].bounds, near[n].density)) return false;
    return true;
}

// One part's levels are in the bound staging buffer (data NULL) or at `data`: they become the texture's
static void TexUpload(R3D_TextureStreamer *t, const TexPart *P, const unsigned char *data)
{
    TexItem *I = &t->items[P->item];
    if (t->s.textures[P->item].stuck) return;
    if (!P->ok) {
        TexFail(t, P->item);
        t->calls.loaded(t->calls.ctx, I->owner, I->index, I->first, 0, false);
        return;
    }
    size_t offsets[LEVELS_MAX] = { 0 };
    for (int l = P->first; l < I->levels; l++) offsets[l] = P->at + RangeSize(I, l + 1);
    R3D_UpdateTextureBC7(I->texture, P->first, I->levels, data, offsets, I->color);
    I->first = P->first;
    t->calls.loaded(t->calls.ctx, I->owner, I->index, I->first, RangeSize(I, I->first), true);
}

// Uploads the oldest job if it is read (wait: when it is). False: there is none to upload
static bool TexUploadJob(R3D_TextureStreamer *t, bool wait)
{
    TexJob *J = &t->job[t->take];
    if (!t->running) return false;
    mtx_lock(&t->lock);
    while (wait && J->state == TEX_READING) cnd_wait(&t->done, &t->lock);
    bool ready = J->state == TEX_READ;
    mtx_unlock(&t->lock);
    if (!ready) return false;
    if (R3D_BindStagingBuffer(&J->buffer)) {
        for (int i = 0; i < J->count; i++) TexUpload(t, &J->parts[i], NULL);
    } else {        // (the driver lost it: asked for again)
        for (int i = 0; i < J->count; i++) {
            TexFail(t, J->parts[i].item);
            t->s.textures[J->parts[i].item].stuck = false;
        }
    }
    R3D_ReleaseStagingBuffer(&J->buffer);
    J->count = 0;
    J->state = TEX_UPLOADED;        // (the worker looks only for TEX_READING)
    t->take = (t->take + 1) % JOBS;
    return true;
}

// The next change as a part at `bytes` of a buffer for at most `most` (one larger alone). NULL: none, or it has to
// wait (t->carried). *more: false when nothing is left to do
static TexPart *NextPart(R3D_TextureStreamer *t, TexPart **parts, int *count, int *cap, size_t *bytes, size_t most, bool drops, bool *more)
{
    R3D_TextureStreamChange c = t->carry;
    if (!t->carried && !(*more = R3D_NextTextureStreamChange(&t->s, drops, &c))) return NULL;
    size_t size = RangeSize(&t->items[c.texture], c.first);
    bool fits = *bytes == 0 || *bytes + size <= most;
    TexPart *P = fits && Reserve((void **)parts, cap, *count + 1, sizeof(TexPart)) ? &(*parts)[(*count)++] : NULL;
    t->carried = P == NULL && *count > 0;
    t->carry = c;
    if (!P && !t->carried) TexFail(t, c.texture);       // (no memory for a single one: it stays as it is)
    if (!P) return NULL;
    *P = (TexPart){ .item = c.texture, .first = c.first, .at = *bytes };
    *bytes += size;
    return P;
}

// Fills free staging buffers with the next changes
static void TexFillJobs(R3D_TextureStreamer *t)
{
    for (;;) {
        TexJob *J = &t->job[t->fill];
        if (J->state == TEX_UPLOADED && R3D_IsStagingBufferFree(&J->buffer)) J->state = TEX_FREE;
        // (the state is the worker's only from TEX_READING on, and then this thread's again at TEX_READ)
        if (J->count > 0 || J->state != TEX_FREE) return;
        size_t bytes = 0;
        bool more = true;
        while (NextPart(t, &J->parts, &J->count, &J->cap, &bytes, JOB_BYTES, true, &more)) {}
        if (J->count == 0) return;
        J->to = TexStart(t) ? R3D_MapStagingBuffer(&J->buffer, bytes, JOB_KEEP) : NULL;
        if (!J->to) {       // (no memory or no thread: these stay as they are)
            for (int i = 0; i < J->count; i++) TexFail(t, J->parts[i].item);
            J->count = 0;
            return;
        }
        mtx_lock(&t->lock);
        J->state = TEX_READING;
        cnd_signal(&t->work);
        mtx_unlock(&t->lock);
        t->fill = (t->fill + 1) % JOBS;
    }
}

typedef struct { R3D_TextureStreamer *t; unsigned char *data; } TexSyncJob;

static void TexSyncRead(void *ctx, int i)
{
    TexSyncJob *J = ctx;
    J->t->parts[i].ok = J->data && TexRead(J->t, &J->t->parts[i], J->data);
}

// Everything wanted, now, as far as it is begun before the time `end`. drops: textures may lose levels
static void TexSync(R3D_TextureStreamer *t, bool drops, double end)
{
    while (TexUploadJob(t, true)) {}
    for (bool more = true; more && (isinf(end) || GetTime() < end);) {
        size_t bytes = 0;
        t->partCount = 0;
        while (NextPart(t, &t->parts, &t->partCount, &t->partCap, &bytes, SYNC_BYTES, drops, &more)) {}
        if (t->partCount == 0) continue;
        TexSyncJob J = { t, malloc(bytes) };
        r3d_work_run(t->partCount, 1, TexSyncRead, &J);
        for (int i = 0; i < t->partCount; i++) TexUpload(t, &t->parts[i], J.data);
        free(J.data);
    }
}

void R3D_LoadStreamedTextures(R3D_TextureStreamer *t)
{
    t->s.limit = INFINITY;
    R3D_LookTextureStream(&t->s, &(R3D_TextureStreamCamera){ .pixels = 1.0f }, true);
    TexSync(t, false, INFINITY);
}

R3D_TextureStreamCamera R3D_GetTextureStreamCamera(Camera3D camera, float aspect, int width, int height)
{
    bool flat = camera.projection == CAMERA_ORTHOGRAPHIC;
    float half = flat ? camera.fovy * 0.5f : tanf(camera.fovy * DEG2RAD * 0.5f);
    aspect = aspect > 0.0f ? aspect : 1.0f;
    float pixels = fmaxf((float)height, (float)width / aspect) / (2.0f * half);
    // (towards a corner of the picture a pixel covers a smaller angle)
    if (!flat) pixels *= 1.0f + half * half * (1.0f + aspect * aspect);
    return (R3D_TextureStreamCamera){ camera.position, Vector3Normalize(Vector3Subtract(camera.target, camera.position)), pixels, flat };
}

static bool SameCamera(const R3D_TextureStreamCamera *a, const R3D_TextureStreamCamera *b)
{
    return memcmp(&a->position, &b->position, sizeof(Vector3)) == 0 && memcmp(&a->forward, &b->forward, sizeof(Vector3)) == 0 &&
           memcmp(&a->pixels, &b->pixels, sizeof(float)) == 0 && a->flat == b->flat;
}

int R3D_UpdateTextureStreamer(R3D_TextureStreamer *t, const R3D_TextureStreamCamera *c, double limit, double settle, bool keep)
{
    if (t->s.limit != limit) t->known = false;      // (looked at again, also for a camera that stands)
    t->s.limit = limit;
    if (settle > 0.0) {
        double end = GetTime() + settle;
        TexSync(t, false, INFINITY);        // (what is under way)
        R3D_LookTextureStream(&t->s, c, true);
        TexSync(t, !keep, end);
        // (the staging buffers now: a new one takes the driver up to 18 ms)
        for (int k = 0; k < JOBS; k++) {
            TexJob *J = &t->job[k];
            if (J->buffer.id || J->state != TEX_FREE || !R3D_MapStagingBuffer(&J->buffer, JOB_KEEP, JOB_KEEP)) continue;
            R3D_BindStagingBuffer(&J->buffer);
            R3D_ReleaseStagingBuffer(&J->buffer);
            J->state = TEX_UPLOADED;
        }
        t->known = !keep;
        t->seen = *c;
        if (keep) {                 // (what this picture wants isn't what the camera does)
            t->s.at = 0;
            t->s.looked = false;
        }
    } else {
        if (t->s.at == 0) t->round = *c;
        if (!t->known || t->s.at != 0 || !SameCamera(&t->seen, c)) {
            t->known = R3D_LookTextureStream(&t->s, c, false);
            if (t->known) t->seen = t->round;
        }
        TexUploadJob(t, false);
        TexFillJobs(t);
    }
    int pending = R3D_GetTextureStreamPending(&t->s) + t->carried;
    for (int k = 0; k < JOBS; k++) pending += t->job[k].count;
    // (not known yet what this camera wants: something may be)
    if (pending == 0 && (!t->known || !SameCamera(&t->seen, c))) pending = 1;
    return pending;
}
