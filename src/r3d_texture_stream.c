/* r3d_texture_stream.c -- R3D Choice of Texture Levels
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Which levels of its textures a scene needs (r3d_texture_stream.h)
#include <r3d/r3d_texture_stream.h>
#include <math.h>
#include <stdlib.h>

#define LEVELS_MAX      16      // of a texture of 32768 px, the largest side

// The bytes of a level of a BC7 texture
static size_t LevelSize(int width, int height, int level)
{
    size_t w = (size_t)(width >> level > 1 ? width >> level : 1), h = (size_t)(height >> level > 1 ? height >> level : 1);
    return (w + 3) / 4 * ((h + 3) / 4) * 16;
}

#define BIAS_STEP       0.25f
#define LEVEL_LOWEST    (-16.0f)
#define WHOLE_LEVEL     (-1.0f)     // the wanted level of a texture that is kept whole

static bool Reserve(void **list, int *cap, int count, size_t size)
{
    if (count <= *cap) return true;
    int n = *cap > 0 ? *cap * 2 : 64;
    if (n < count) n = count;
    void *bigger = realloc(*list, (size_t)n * size);
    if (!bigger) return false;
    *list = bigger;
    *cap = n;
    return true;
}

void R3D_FreeTextureStream(R3D_TextureStream *s)
{
    free(s->textures);
    free(s->users);
    free(s->order);
    *s = (R3D_TextureStream){ 0 };
}

int R3D_GetTextureStreamTop(int width, int height, int levels)
{
    int top = 0;
    while (top + 1 < levels && ((width >> top) > R3D_TEXTURE_STREAM_SMALL || (height >> top) > R3D_TEXTURE_STREAM_SMALL) &&
           ((width >> top) & 1) == 0 && ((height >> top) & 1) == 0) top++;
    return top;
}

double R3D_GetTextureStreamBytes(const R3D_TextureStreamEntry *t, int first)
{
    double bytes = 0.0;
    for (int l = first; l < t->levels; l++) bytes += (double)LevelSize(t->width, t->height, l);
    return bytes;
}

int R3D_AddTextureStreamEntry(R3D_TextureStream *s, int width, int height, int levels, int first)
{
    int n = s->textureCount + 1;
    if (!Reserve((void **)&s->textures, &s->textureCap, n, sizeof(R3D_TextureStreamEntry)) ||
        !Reserve((void **)&s->order, &s->orderCap, n, sizeof(int))) return -1;
    R3D_TextureStreamEntry *t = &s->textures[n - 1];
    *t = (R3D_TextureStreamEntry){ .width = width, .height = height, .levels = levels, .top = R3D_GetTextureStreamTop(width, height, levels),
                        .first = first, .level = INFINITY, .nextLevel = INFINITY };
    s->held += R3D_GetTextureStreamBytes(t, first);
    s->order[n - 1] = n - 1;
    s->looked = false;
    return s->textureCount++;
}

bool R3D_AddTextureStreamUser(R3D_TextureStream *s, int texture, BoundingBox bounds, float density)
{
    if (!Reserve((void **)&s->users, &s->userCap, s->userCount + 1, sizeof(R3D_TextureStreamUser))) return false;
    s->users[s->userCount++] = (R3D_TextureStreamUser){ bounds, density, texture };
    return true;
}

void R3D_KeepTextureStreamWhole(R3D_TextureStream *s, int texture, int by)
{
    s->textures[texture].whole += by;
}

// The first level a texture should have when `add` is added to what is wanted. A close one (level below 0) gives way last
static int FirstFor(const R3D_TextureStreamEntry *t, float add)
{
    if (t->whole > 0) return 0;
    float l = t->level;
    if (l < 0.0f && add > 0.0f) l = fmaxf(l, LEVEL_LOWEST) / -LEVEL_LOWEST;     // (-1 .. 0)
    l = floorf(l + add);
    return l <= 0.0f ? 0 : l >= (float)t->top ? t->top : (int)l;
}

static double BytesFor(const R3D_TextureStream *s, float add)
{
    double bytes = 0.0;
    for (int i = 0; i < s->textureCount; i++) {
        const R3D_TextureStreamEntry *t = &s->textures[i];
        bytes += R3D_GetTextureStreamBytes(t, t->stuck ? t->first : FirstFor(t, add));
    }
    return bytes;
}

// The smallest bias with which everything wanted fits into `limit`
static float BiasFor(const R3D_TextureStream *s, double limit)
{
    if (!(limit < INFINITY) || BytesFor(s, 0.0f) <= limit) return 0.0f;
    int low = 0, high = (int)((LEVELS_MAX + 1) / BIAS_STEP);        // (`high` is taken when nothing fits)
    while (high - low > 1) {
        int mid = (low + high) / 2;
        if (BytesFor(s, (float)mid * BIAS_STEP) <= limit) high = mid;
        else low = mid;
    }
    return (float)high * BIAS_STEP;
}

static bool Before(const R3D_TextureStream *s, int a, int b)
{
    const R3D_TextureStreamEntry *x = &s->textures[a], *y = &s->textures[b];
    if ((x->whole > 0) != (y->whole > 0)) return x->whole > 0;
    int mx = x->first - FirstFor(x, s->bias), my = y->first - FirstFor(y, s->bias);
    if (mx != my) return mx > my;
    if (mx > 0) {
        if (x->ahead != y->ahead) return x->ahead;
        if (x->distance != y->distance) return x->distance < y->distance;
    } else if (x->level != y->level) return x->level < y->level;
    return a < b;
}

// (heap sort: qsort takes no context)
static void Sort(R3D_TextureStream *s)
{
    int *o = s->order, n = s->textureCount;
    for (int start = n / 2 - 1, end = n; end > 1;) {
        int i, v;
        if (start >= 0) v = o[i = start--];
        else {
            v = o[--end];
            o[end] = o[0];
            i = 0;
        }
        for (int c; (c = 2 * i + 1) < end; i = c) {
            if (c + 1 < end && Before(s, o[c], o[c + 1])) c++;
            if (!Before(s, v, o[c])) break;
            o[i] = o[c];
        }
        o[i] = v;
    }
}

bool R3D_LookTextureStream(R3D_TextureStream *s, const R3D_TextureStreamCamera *camera, bool all)
{
    if (all) s->at = 0;
    int end = all || s->userCount - s->at <= R3D_TEXTURE_STREAM_SLICE ? s->userCount : s->at + R3D_TEXTURE_STREAM_SLICE;
    if (s->at == 0)
        for (int i = 0; i < s->textureCount; i++) {
            s->textures[i].nextLevel = s->textures[i].nextDistance = INFINITY;
            s->textures[i].nextAhead = false;
        }
    for (int i = s->at; i < end; i++) {
        const R3D_TextureStreamUser *u = &s->users[i];
        const BoundingBox *b = &u->bounds;
        Vector3 e = camera->position;
        float x = fmaxf(fmaxf(b->min.x - e.x, e.x - b->max.x), 0.0f), y = fmaxf(fmaxf(b->min.y - e.y, e.y - b->max.y), 0.0f),
              z = fmaxf(fmaxf(b->min.z - e.z, e.z - b->max.z), 0.0f);
        float distance = sqrtf(x * x + y * y + z * z);
        float reach = camera->flat ? 1.0f : distance - R3D_TEXTURE_STREAM_AHEAD;
        float level = u->density > 0.0f && reach > 0.0f ? log2f(u->density * reach / camera->pixels) : -INFINITY;
        R3D_TextureStreamEntry *t = &s->textures[u->texture];
        if (level > t->nextLevel || (level == t->nextLevel && distance >= t->nextDistance)) continue;
        t->nextLevel = level;
        t->nextDistance = distance;
        Vector3 f = camera->forward;
        t->nextAhead = distance == 0.0f || ((b->min.x + b->max.x) * 0.5f - e.x) * f.x + ((b->min.y + b->max.y) * 0.5f - e.y) * f.y +
                                           ((b->min.z + b->max.z) * 0.5f - e.z) * f.z > 0.0f;
    }
    s->at = end;
    if (end < s->userCount) return false;
    s->at = 0;
    for (int i = 0; i < s->textureCount; i++) {
        R3D_TextureStreamEntry *t = &s->textures[i];
        t->level = t->whole > 0 ? WHOLE_LEVEL : t->nextLevel;
        t->distance = t->nextDistance;
        t->ahead = t->nextAhead;
    }
    // (less is held back only once there is a tenth of the limit to spare: nothing goes back and forth at the limit)
    float bias = BiasFor(s, s->limit);
    if (bias < s->bias) bias = fminf(BiasFor(s, s->limit * 0.9), s->bias);
    s->bias = bias;
    Sort(s);
    s->looked = true;
    return true;
}

static void Take(R3D_TextureStream *s, int texture, int first, R3D_TextureStreamChange *change)
{
    R3D_TextureStreamEntry *t = &s->textures[texture];
    s->held += R3D_GetTextureStreamBytes(t, first) - R3D_GetTextureStreamBytes(t, t->first);
    t->first = first;
    *change = (R3D_TextureStreamChange){ texture, first };
}

bool R3D_NextTextureStreamChange(R3D_TextureStream *s, bool drops, R3D_TextureStreamChange *change)
{
    if (!s->looked) return false;
    bool blocked = false;
    for (int k = 0; k < s->textureCount; k++) {
        int i = s->order[k];
        const R3D_TextureStreamEntry *t = &s->textures[i];
        int first = FirstFor(t, s->bias);
        if (t->stuck || t->first <= first) continue;
        if (t->whole == 0 && s->held + R3D_GetTextureStreamBytes(t, first) - R3D_GetTextureStreamBytes(t, t->first) > s->limit) {
            blocked = true;
            continue;
        }
        Take(s, i, first, change);
        return true;
    }
    if (!drops) return false;
    // Over the limit, or a load waits for room: at once down to what is wanted, the least urgent first. Else one level late
    bool tight = blocked || s->held > s->limit;
    for (int k = s->textureCount - 1; k >= 0; k--) {
        int i = s->order[k];
        const R3D_TextureStreamEntry *t = &s->textures[i];
        int first = FirstFor(t, tight ? s->bias : s->bias - 1.0f);
        if (t->stuck || t->first >= first) continue;
        Take(s, i, first, change);
        return true;
    }
    return false;
}

void R3D_FailTextureStreamChange(R3D_TextureStream *s, int texture, int first)
{
    R3D_TextureStreamChange c;
    Take(s, texture, first, &c);
    s->textures[texture].stuck = true;
}

int R3D_GetTextureStreamPending(const R3D_TextureStream *s)
{
    int n = 0;
    for (int i = 0; i < s->textureCount; i++) {
        const R3D_TextureStreamEntry *t = &s->textures[i];
        n += !t->stuck && t->first > FirstFor(t, s->bias);
    }
    return n;
}
