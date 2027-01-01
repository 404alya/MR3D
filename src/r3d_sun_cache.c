/* r3d_sun_cache.c -- R3D Sun Shadow Cache
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_sun_cache.h>
#include <raymath.h>
#include <math.h>
#include <string.h>

// ========================================
// BOXES AND MAPS
// ========================================

bool R3D_IsBoxInSunMap(BoundingBox b, Matrix viewProj)
{
    const float m = 1.01f;      // a little margin for float rounding
    float x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
    for (int c = 0; c < 8; c++) {
        Vector3 q = { (c & 1) ? b.max.x : b.min.x, (c & 2) ? b.max.y : b.min.y, (c & 4) ? b.max.z : b.min.z };
        Vector3 n = Vector3Transform(q, viewProj);
        x0 = fminf(x0, n.x); x1 = fmaxf(x1, n.x);
        y0 = fminf(y0, n.y); y1 = fmaxf(y1, n.y);
    }
    return x1 >= -m && x0 <= m && y1 >= -m && y0 <= m;
}

static bool BoxesInMap(const BoundingBox *boxes, int count, Matrix viewProj)
{
    if (count < 0) return true;
    for (int i = 0; i < count; i++) if (R3D_IsBoxInSunMap(boxes[i], viewProj)) return true;
    return false;
}

static const BoundingBox *MoverBounds(const R3D_ShadowMovers *v, int i)
{
    size_t stride = v->boundsStride ? v->boundsStride : sizeof(BoundingBox);
    return (const BoundingBox *)(const void *)((const char *)v->bounds + (size_t)i * stride);
}

// Whether a mover, where it stands now, reaches the map
static bool MoversInMap(const R3D_ShadowMovers *v, Matrix viewProj)
{
    for (int i = 0; i < v->count; i++) if (R3D_IsBoxInSunMap(*MoverBounds(v, i), viewProj)) return true;
    return false;
}

// The part of the map (uv 0..1, its lower left corner first) the movers that moved since the last frame cover, before
// and after (their light-space boxes, clamped to the map); false when none of them reaches it
static bool MovedRect(const R3D_ShadowMovers *v, Matrix viewProj, Rectangle *r)
{
    float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (int i = 0; i < v->count; i++) {
        if (!v->moved[i] || !R3D_IsBoxInSunMap(v->swept[i], viewProj)) continue;
        const BoundingBox *b = &v->swept[i];
        for (int c = 0; c < 8; c++) {
            Vector3 q = { (c & 1) ? b->max.x : b->min.x, (c & 2) ? b->max.y : b->min.y, (c & 4) ? b->max.z : b->min.z };
            Vector3 n = Vector3Transform(q, viewProj);
            x0 = fminf(x0, n.x); x1 = fmaxf(x1, n.x);
            y0 = fminf(y0, n.y); y1 = fmaxf(y1, n.y);
        }
    }
    if (!(x0 <= x1)) return false;
    x0 = Clamp(x0 * 0.5f + 0.5f, 0.0f, 1.0f);
    y0 = Clamp(y0 * 0.5f + 0.5f, 0.0f, 1.0f);
    x1 = Clamp(x1 * 0.5f + 0.5f, 0.0f, 1.0f);
    y1 = Clamp(y1 * 0.5f + 0.5f, 0.0f, 1.0f);
    *r = (Rectangle){ x0, y0, x1 - x0, y1 - y0 };
    return true;
}

// ========================================
// WHAT IS KEPT
// ========================================

void R3D_InitSunShadows(R3D_SunShadows *c)
{
    memset(c, 0, sizeof(*c));
    R3D_ClearSunTiles(&c->tiles);
    for (int k = 0; k < R3D_SUN_CASCADE_MAX; k++) c->overlayOf[k] = -1;
}

void R3D_ForgetSunShadows(R3D_SunShadows *c)
{
    R3D_ForgetSunTiles(&c->tiles);
    c->fit.valid = false;
}

void R3D_ClearSunShadows(R3D_SunShadows *c)
{
    R3D_ClearSunTiles(&c->tiles);
    c->fit = (R3D_SunFit){ 0 };
}

void R3D_UnloadSunShadows(R3D_SunShadows *c)
{
    memset(c->map, 0, sizeof(c->map));
    for (int k = 0; k < R3D_SUN_CASCADE_MAX; k++) {
        if (c->overlayLoaded[k]) R3D_UnloadShadowMap(c->overlay[k]);
        c->overlayLoaded[k] = false;
        c->overlayOf[k] = -1;
    }
    if (c->farLoaded) R3D_UnloadShadowMap(c->far);
    c->farLoaded = c->farFailed = c->farValid = false;
    R3D_ForgetSunShadows(c);
}

static int TouchTiles(R3D_SunShadows *c, const BoundingBox *boxes, int count)
{
    int stale = 0;
    for (int i = 0; i < R3D_GetSunTileCount(); i++) {
        R3D_SunTile *t = &c->tiles.tile[i];
        if (!t->valid || !BoxesInMap(boxes, count, t->viewProj)) continue;
        t->valid = false;
        stale++;
    }
    return stale;
}

int R3D_TouchSunShadows(R3D_SunShadows *c, const BoundingBox *boxes, int count)
{
    int stale = TouchTiles(c, boxes, count);
    if (c->farValid && BoxesInMap(boxes, count, c->farViewProj)) { c->farValid = false; stale++; }
    if (c->fit.valid && BoxesInMap(boxes, count, c->fit.viewProj)) { c->fit.valid = false; stale++; }
    return stale;
}

// Whether the far map fitted to `f` also does for `n`
static bool FarPlanCovers(const R3D_SunFarPlan *f, const R3D_SunFarPlan *n)
{
    return n->box.min.x >= f->box.min.x && n->box.min.y >= f->box.min.y && n->box.min.z >= f->box.min.z &&
           n->box.max.x <= f->box.max.x && n->box.max.y <= f->box.max.y && n->box.max.z <= f->box.max.z &&
           n->takes == f->takes && n->beyond <= f->beyond && n->low >= f->low;
}

void R3D_SaveSunState(const R3D_SunShadows *c, unsigned int version, R3D_SunState *state)
{
    memcpy(state->map, c->map, sizeof(state->map));
    state->tiles = c->tiles;
    state->fit = c->fit;
    state->tilesValid = c->tiles.version == version;
    state->fitValid = c->fit.valid && c->fit.version == version;
    state->saved = true;
}

void R3D_UseSunState(R3D_SunShadows *c, const R3D_ShadowMap *maps, const R3D_SunState *state, unsigned int version)
{
    memcpy(c->map, maps, sizeof(c->map));
    // (the overlays hold the other scene's casters that stand still: drawn again)
    for (int k = 0; k < R3D_SUN_CASCADE_MAX; k++) c->overlayOf[k] = -1;
    if (!state) {
        R3D_ClearSunShadows(c);
        return;
    }
    c->tiles = state->tiles;
    c->fit = state->fit;
    c->tiles.version = state->tilesValid ? version : 0;
    if (state->fitValid) c->fit.version = version;
    else c->fit.valid = false;
}

int R3D_CarrySunTiles(R3D_SunShadows *c, unsigned int from, unsigned int to, const BoundingBox *boxes, int count)
{
    int stale = 0;
    if (c->tiles.version == from) {
        stale += TouchTiles(c, boxes, count);
        c->tiles.version = to;
    }
    if (c->fit.valid && c->fit.version == from) {
        if (BoxesInMap(boxes, count, c->fit.viewProj)) { c->fit.valid = false; stale++; }
        else c->fit.version = to;
    }
    return stale;
}

int R3D_CarrySunShadows(R3D_SunShadows *c, unsigned int from, unsigned int to, const BoundingBox *boxes, int count,
                        const R3D_SunFarPlan *far)
{
    int stale = 0;
    if (c->tiles.version == from) {
        stale += TouchTiles(c, boxes, count);
        c->tiles.version = to;
    }
    if (c->farValid && c->farVersion == from) {
        if ((far && !FarPlanCovers(&c->farPlan, far)) || BoxesInMap(boxes, count, c->farViewProj)) { c->farValid = false; stale++; }
        else c->farVersion = to;
    }
    if (c->fit.valid && c->fit.version == from) {
        if (BoxesInMap(boxes, count, c->fit.viewProj)) { c->fit.valid = false; stale++; }
        else c->fit.version = to;
    }
    return stale;
}

// ========================================
// THE FAR MAP
// ========================================

bool R3D_IsSunFarStale(const R3D_SunShadows *c, R3D_Light sun, unsigned int version)
{
    return !(c->farLoaded && c->farValid && c->farVersion == version && c->farRange == sun.range &&
             memcmp(&c->farDir, &sun.direction, sizeof(Vector3)) == 0);
}

void R3D_FitSunFar(R3D_SunShadows *c, R3D_Light sun, const R3D_SunFarPlan *plan, unsigned int version)
{
    c->farPlan = *plan;
    c->farDir = sun.direction;
    c->farRange = sun.range;
    c->farViewProj = R3D_GetSunFarMatrix(sun.direction, &c->farPlan, &c->farHalf);
    c->farLeft = false;
    c->farValid = true;
    c->farVersion = version;
}

// Whether the far map serves the last cascade in this push: not once a mover went to where the map doesn't hold it or
// its shadow down to the lowest ground (until the map is fitted anew, so nothing flips at a border)
static bool FarServes(R3D_SunShadows *c, const R3D_ShadowMovers *v)
{
    if (!c->farPlan.takes || c->farLeft) return false;
    Vector3 dir = Vector3Normalize(c->farDir);
    for (int m = 0; v && m < v->count; m++) {
        BoundingBox b = *MoverBounds(v, m);
        for (int i = 0; b.min.x <= b.max.x && i < 16; i++) {
            Vector3 q = { (i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z };
            if (i & 8) q = Vector3Add(q, Vector3Scale(dir, fmaxf(q.y - c->farPlan.low, 0.0f) / fabsf(dir.y)));
            Vector3 n = Vector3Transform(q, c->farViewProj);
            if (fabsf(n.x) <= 1.0f && fabsf(n.y) <= 1.0f && fabsf(n.z) <= 1.0f) continue;
            TraceLog(LOG_INFO, "R3D: a moving object left the sun's far shadow map: the last cascade has its own");
            c->farLeft = true;
            return false;
        }
    }
    return true;
}

// ========================================
// THE PUSH
// ========================================

int R3D_GetSunSlots(const R3D_SunPush *push, bool farServes)
{
    // (a picture from another eye would evict the camera's only tile, so it is lit through the far map: where that
    // can't be, two)
    return push->compact && push->mode == R3D_SUN_SHADOW_TILES && (farServes || !push->otherEyes) ? 1 : 2;
}

bool R3D_IsSunSlotUsed(int slots, int near, int i, bool fogSlot)
{
    // (with one tile per cascade the fog bake has no spare slot to draw its map in: it gets slot 1)
    if (slots == 1 && i == 1) return fogSlot;
    return i / 2 < near && (slots == 2 || i % 2 == 0);
}

// The maps this push needs and doesn't have yet, in one allocation (R3D_ReserveShadowMaps: each later growth of the
// array would hold the old and the new one at once)
static void LoadMaps(R3D_SunShadows *c, const R3D_SunPush *push, int slots, int near, bool far)
{
    int missing = far && !c->farLoaded && !c->farFailed;
    for (int i = 0; i < R3D_GetSunTileCount(); i++) missing += !c->map[i].handle && R3D_IsSunSlotUsed(slots, near, i, push->fogSlot);
    if (missing == 0) return;
    R3D_ReserveShadowMaps(R3D_LIGHT_DIR, missing);
    for (int i = 0; i < R3D_GetSunTileCount(); i++) {
        if (c->map[i].handle || !R3D_IsSunSlotUsed(slots, near, i, push->fogSlot)) continue;
        c->map[i] = R3D_LoadShadowMap(R3D_LIGHT_DIR);
        if (push->owner) push->owner[i] = c->map[i];
        c->tiles.tile[i].valid = false;
    }
    if (!far || c->farLoaded || c->farFailed) return;
    c->far = R3D_LoadShadowMap(R3D_LIGHT_DIR);
    c->farLoaded = R3D_IsShadowMapValid(c->far);
    if (!c->farLoaded) {
        TraceLog(LOG_WARNING, "R3D: no layer for the sun's far shadow map: no shadows past the range");
        c->farFailed = true;
    }
}

// The map of a slot with its settings. cascade: whose tile it is, -1: a single map (the camera-fitted one, the fog's)
static R3D_ShadowMap SlotMap(const R3D_SunShadows *c, int slot, R3D_Layer staticLayers, const R3D_SunTuning *tuning, int cascade,
                             float range)
{
    R3D_ShadowMap m = c->map[slot];
    if (staticLayers) m.cullMask = staticLayers;
    R3D_TuneSunMap(&m, tuning, cascade, range);
    return m;
}

// The sun with the kept map `base` (fixedViewProj: a tile's matrix, NULL: R3D's camera fit; viewProj: the matrix the
// map is sampled with; of: which map it is), or with the overlay while a mover stands in it: drawn again only when a
// mover in it moved, the base was drawn or it held another map. True when it was drawn. k: the cascade (0 for the
// camera-fitted map). Makes exactly one push, the one the caller names the cascade for
static bool PushWithMovers(R3D_SunShadows *c, const R3D_SunPush *push, int k, R3D_ShadowMap base, const Matrix *fixedViewProj,
                           Matrix viewProj, int of, bool update)
{
    const R3D_ShadowMovers *v = push->movers;
    bool reach = v && v->drawn && MoversInMap(v, viewProj);
    if (reach && !c->overlayLoaded[k]) {
        c->overlay[k] = R3D_LoadShadowMap(R3D_LIGHT_DIR);
        c->overlayLoaded[k] = R3D_IsShadowMapValid(c->overlay[k]);
        c->overlayOf[k] = -1;
    }
    if (!reach || !c->overlayLoaded[k]) {
        c->overlayOf[k] = -1;
        if (fixedViewProj) R3D_PushLightFixedShadow(push->sun, base, *fixedViewProj, update);
        else R3D_PushLightEx(push->sun, base, update);
        return false;
    }
    R3D_ShadowMap over = base;
    over.handle = c->overlay[k].handle;
    over.cullMask = v->layer;
    Rectangle rect;
    if (update || c->overlayOf[k] != of) {
        R3D_PushLightShadowOver(push->sun, over, base, fixedViewProj, update);
        c->overlayOf[k] = of;
        return true;
    }
    if (v->anyMoved && MovedRect(v, viewProj, &rect)) {
        // only where the ones that moved were and are (the rest of the overlay holds the others as they stand)
        R3D_PushLightShadowOverRect(push->sun, over, base, fixedViewProj, false, rect);
        return true;
    }
    if (fixedViewProj) R3D_PushLightFixedShadow(push->sun, over, *fixedViewProj, false);
    else R3D_PushLightEx(push->sun, over, false);
    return false;
}

// The far map, after the cascades that have tiles: as the cascades from `from` on, then as the sun's far map
static bool PushFar(R3D_SunShadows *c, const R3D_SunPush *push, int from, bool draw)
{
    R3D_ShadowMap map = c->far;
    if (push->staticLayers) map.cullMask = push->staticLayers;
    R3D_TuneSunFarMap(&map, &push->tuning, c->farHalf, push->sun.range);
    bool over = false;
    // (a picture of what stands still draws the map without the overlays that hold its old depth)
    for (int k = 0; push->still && draw && k < R3D_SUN_CASCADE_MAX; k++)
        if (c->overlayOf[k] == R3D_SUN_OVERLAY_FAR) c->overlayOf[k] = -1;
    for (int k = from; k < R3D_GetSunCascadeCount(); k++) {
        R3D_SetPushCascade(k, R3D_GetSunCascade(push->sun.range, R3D_GetSunCascadeCount(), k).end);
        if (push->still) R3D_PushLightFixedShadow(push->sun, map, c->farViewProj, draw);
        else over |= PushWithMovers(c, push, k, map, &c->farViewProj, c->farViewProj, R3D_SUN_OVERLAY_FAR, draw);
        draw = false;
    }
    R3D_SetPushSunFar();
    R3D_PushLightFixedShadow(push->sun, map, c->farViewProj, draw);
    return over;
}

// Static tiles, chosen by the eye's position only. Cascade k is pushed after cascade k - 1: R3D_SetPushCascade names it
// for its one push (cascade 0 adds the sun). Compact: the far map takes the place of the last one, and of all in a
// picture from another eye
static R3D_SunPushResult PushTiles(R3D_SunShadows *c, const R3D_SunPush *push, bool farFitted)
{
    R3D_SunPushResult r = { 0 };
    int cascades = R3D_GetSunCascadeCount(), mapSize = R3D_GetShadowLayerSize(R3D_LIGHT_DIR);
    float range = push->sun.range;
    bool far = push->far && range > 0.0f && !c->farFailed;
    bool farDraw = far && farFitted;
    bool serves = far && FarServes(c, push->movers);
    int near = serves ? cascades - 1 : cascades, slots = R3D_GetSunSlots(push, serves);
    LoadMaps(c, push, slots, near, far);
    if (far && !c->farLoaded) {     // (no layer left for it)
        far = farDraw = serves = false;
        near = cascades;
        slots = R3D_GetSunSlots(push, false);
        LoadMaps(c, push, slots, near, false);
    }
    c->slots = slots;
    if (serves && push->still) near = 0;
    for (int k = 0; k < near; k++) {
        bool drawn = false;
        int tile = R3D_SelectSunTile(&c->tiles, cascades, k, slots, push->sun.direction, range, mapSize, push->home,
                                     push->camera.position, push->version, &drawn);
        if (drawn) {
            TraceLog(LOG_INFO, "R3D: sun shadow tile %d (cascade %d) drawn (%d so far)", tile, k, c->tiles.renders);
            r.drawn++;
        }
        Matrix vp = c->tiles.tile[tile].viewProj;
        R3D_SetPushCascade(k, R3D_GetSunCascade(range, cascades, k).end);
        r.overlay |= PushWithMovers(c, push, k, SlotMap(c, tile, push->staticLayers, &push->tuning, k, range), &vp, vp, tile, drawn);
    }
    if (far) r.overlay |= PushFar(c, push, near, farDraw);
    if (farDraw) {
        TraceLog(LOG_INFO, "R3D: sun far shadow drawn: %.0f m square, %.1f cm texels", 2.0f * c->farHalf.x,
                 200.0f * c->farHalf.x / (float)mapSize);
        r.drawn++;
    }
    return r;
}

R3D_SunPushResult R3D_PushSunShadows(R3D_SunShadows *c, const R3D_SunPush *push, bool farFitted)
{
    if (push->mode == R3D_SUN_SHADOW_TILES) return PushTiles(c, push, farFitted);

    // One map fitted to the camera, drawn again when it no longer covers the view. With cascades it has a quarter of the
    // layer's texels (or less), and it is pushed as one map without a cascade call
    R3D_SunPushResult r = { 0 };
    c->slots = 2;
    LoadMaps(c, push, 2, R3D_GetSunCascadeCount(), false);
    bool update = push->mode == R3D_SUN_SHADOW_ALWAYS ||
        R3D_UpdateSunFit(&c->fit, push->sun.direction, push->sun.range, push->camera, push->aspect,
                         R3D_GetShadowLayerSize(R3D_LIGHT_DIR), push->version);
    r.drawn = update;
    r.overlay = PushWithMovers(c, push, 0, SlotMap(c, 0, push->staticLayers, &push->tuning, -1, push->sun.range), NULL,
                               c->fit.viewProj, R3D_SUN_OVERLAY_FIT, update);
    return r;
}

// ========================================
// THE FOG
// ========================================

void R3D_BakeSunFog(R3D_SunShadows *c, R3D_Light sun, const R3D_SunTuning *tuning, R3D_SunShadowMode mode, R3D_Layer staticLayers,
                    BoundingBox region, float voxel, int subsamples, unsigned int version)
{
    // Its map goes into the other slot of the last cascade: that tile is forgotten
    bool tiles = mode == R3D_SUN_SHADOW_TILES;
    int last = 2 * (R3D_GetSunCascadeCount() - 1);
    int slot = (tiles && c->tiles.current[last / 2] == last + 1) ? last : last + 1;
    if (tiles && c->slots == 1) slot = 1;       // (no other slot: the bake's own, R3D_IsSunSlotUsed)
    if (tiles) {
        c->tiles.tile[slot].valid = false;
        if (c->tiles.current[last / 2] == slot) c->tiles.current[last / 2] = -1;
    }
    R3D_BakeFogSunVisibility(SlotMap(c, slot, staticLayers, tuning, -1, sun.range),
                             R3D_GetSunBoxMatrix(sun.direction, region, 2.0f, false, 0.0f, NULL), region, voxel, subsamples);
    c->fogVersion = version;
}

bool R3D_IsSunFogKept(Vector3 sunDir, BoundingBox region, const BoundingBox *boxes, int count)
{
    return !BoxesInMap(boxes, count, R3D_GetSunBoxMatrix(sunDir, region, 2.0f, false, 0.0f, NULL));
}

void R3D_ClearSunFog(R3D_SunShadows *c)
{
    if (c->fogVersion) R3D_ClearFogSunVisibility();
    c->fogVersion = 0;
}
