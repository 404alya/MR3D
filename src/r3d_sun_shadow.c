/* r3d_sun_shadow.c -- R3D Sun Shadow Layout
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_sun_shadow.h>
#include <r3d/r3d_core.h>
#include <raymath.h>
#include <rlgl.h>
#include <math.h>
#include <string.h>

// floorf(v) as an int, clamped (NaN -> 0): a camera far outside any sane scene must not overflow a cell index
static int CellKey(float v)
{
    float f = floorf(v);
    if (f != f) return 0;
    return f < -1e8f ? -100000000 : f > 1e8f ? 100000000 : (int)f;
}

// R3D's light-space basis for a directional light (light_dir_view_proj in
// r3d/src/modules/r3d_light.c): x = lightRight, y = lightUp, z = dir
static void LightBasis(Vector3 dir, Vector3 *right, Vector3 *up)
{
    float ax = fabsf(dir.x), ay = fabsf(dir.y), az = fabsf(dir.z);
    Vector3 ref = (ax <= ay && ax <= az) ? (Vector3){ 1, 0, 0 } : (ay <= az) ? (Vector3){ 0, 1, 0 } : (Vector3){ 0, 0, 1 };
    *right = Vector3Normalize(Vector3CrossProduct(ref, dir));
    *up = Vector3CrossProduct(dir, *right);
}

// R3D's fit radius: bounding sphere of a camera frustum out to `range`
static float FitRadius(float range, float fovy, float aspect)
{
    float camNear = range / 1000.0f, camFar = range;
    float farH = camFar * tanf(fovy * DEG2RAD * 0.5f);
    float halfDepth = (camFar - camNear) * 0.5f;
    return sqrtf(farH * farH * (1.0f + aspect * aspect) + halfDepth * halfDepth);
}

// Sun and boxes are static, so the shadow depth is a pure function of the map. Instead
// of R3D's camera-fitted map (which moves with every step and turn and had to be
// re-rendered for ~21% of the frames while turning, 1.2 ms + 0.37 ms min/max each),
// the sun's shadow comes from world-fixed tiles: orthographic maps on a fixed grid in
// light space, rendered once and then only sampled (R3D_PushLightFixedShadow, R3D
// patch 7). Which tile is used depends only on the eye position, so turning never
// re-renders anything, and the two tiles per cascade cached in R3D's directional layers cover
// the play area around the tile home (for the monolith map: every viewpoint and
// verification shot), so there a tile is drawn once per map load. Elsewhere a new tile is
// drawn when the eye enters a new cell (with one cascade: every ~90 m of travel across the sun direction; the
// nearer cascades have smaller cells, 11 m for the first at range 100 and four cascades).
//
// Each tile has exactly the texel size and depth range of R3D's fit for a 70 deg,
// 16:9 view (8192 px / 100 m: 3.69 cm texels, 403 m deep), and its centre is snapped
// to the same world-space texel lattice. So at 16:9 the texel grid, depth precision,
// biases and PCF footprint are the ones the camera-fitted map had (wider screens used
// a larger radius there: 1920x1006 had 3.88 cm texels, so tiles are sharper).
//
// Coverage: shadows are weighted only within `range` of the eye (R3D fades them by
// distance from the eye, patch 4; the fog's march samples lie within that too), and
// the map's own edge fade is the outer SHADOW_EDGE_FADE. A tile is used only while
// every point within `range` of the eye stays inside that, so the fades are exactly 1
// wherever shadows show: same result as the camera-fitted map, minus 16-bit depth
// rounding. Casters toward the sun beyond the near plane are flattened onto it by
// GL_DEPTH_CLAMP (pancaking, R3D_EnableShadowPancaking), so tall far-away
// casters still shadow.
//
// Cascades (R3D_HINT_SHADOW_DIR_CASCADES, 1..4): one tile pair only resolves a 100 m
// sun near the eye, so the sun's shadow is split into C cascades, each with its own tile pair. Cascade k
// serves eye distances up to its end, range * 1.8^(k + 1 - C) (17, 31, 56, 100 m for C = 4 and range 100;
// the shaders blend the last 15 % of each end into the next). Its tile is fitted to that end: an eye within
// `reach` = (0.45 - 0.2 end / range) * end of the tile's centre is served, and the radius is
// (end + reach) / (1 - 2 SHADOW_EDGE_FADE), so every point within `end` of such an eye lies in the tile's
// fade-free centre, and the blend band lies in cascade k + 1's tile as well. The layers are
// M = round16(shadow.size / sqrt(C)) texels per side: 2 C M^2 texels in all, as much as 2 layers of
// shadow.size, with a texel of 2 R / M per cascade (near the eye much finer, far away coarser than one map).
// Beyond CASCADE_NEAR_RANGE the split stops following the range: cascade 0 keeps the end it has at that
// range and the ratio between the ends grows instead (range 400, C = 4: 17, 49, 140, 400 m), so a longer
// sun.range doesn't coarsen the shadows near the eye. The biases and softness are tuned against the one map
// of min(range, CASCADE_NEAR_RANGE) for the same reason (SunShadowMap).

#define CASCADE_NEAR_RANGE  100.0f  // m: up to this sun.range the cascade ends are range * 1.8^(k + 1 - C)
#define SHADOW_EDGE_FADE    0.01f   // SHADOW_DIR_EDGE_FADE in r3d/shaders/include/wrap/light.glsl
#define TILE_FIT_ASPECT     (16.0f / 9.0f)
#define TILE_FIT_FOVY       70.0f   // the cameras' fovy
#define TILE_Z_EXTENSION    100.0f  // R3D's zExtension: depth window = 2 * radius + this
#define TILE_HYSTERESIS     3.0f    // m: cells are this much smaller than what a tile covers

// The sun's shadow cascades: R3D's hint (the layers R3D allocated), 1 without the patched R3D
int R3D_GetSunCascadeCount(void)
{
    int c = R3D_GetHint(R3D_HINT_SHADOW_DIR_CASCADES);
    return c < 1 ? 1 : c > R3D_SUN_CASCADE_MAX ? R3D_SUN_CASCADE_MAX : c;
}

// Tile slots in use: two per cascade
int R3D_GetSunTileCount(void)
{
    return 2 * R3D_GetSunCascadeCount();
}

// Every tile is stale and none is in use (the map, its settings or the shadow mode changed)
void R3D_ForgetSunTiles(R3D_SunTiles *t)
{
    for (int i = 0; i < R3D_GetSunTileCount(); i++) t->tile[i].valid = false;
    for (int k = 0; k < R3D_SUN_CASCADE_MAX; k++) t->current[k] = -1;
}

// No tiles, none in use (a new map or a new set: the state a load starts with)
void R3D_ClearSunTiles(R3D_SunTiles *t)
{
    memset(t, 0, sizeof(*t));
    for (int k = 0; k < R3D_SUN_CASCADE_MAX; k++) t->current[k] = -1;
}

// Half-extents (light-space x/y and z) of the eye positions a tile can serve
static void TileReach(float range, float *hxy, float *hz, float *radius, float *halfDepth)
{
    *radius = FitRadius(range, TILE_FIT_FOVY, TILE_FIT_ASPECT);
    *halfDepth = (2.0f * *radius + TILE_Z_EXTENSION) * 0.5f;
    *hxy = *radius * (1.0f - 2.0f * SHADOW_EDGE_FADE) - range;
    *hz = *halfDepth * (1.0f - 2.0f * SHADOW_EDGE_FADE) - range;
}

// Cascade k of `cascades` for the sun's range. One cascade is TileReach's tile, unchanged. Cascade k ends at
// range * 1.8^(k + 1 - cascades), so the last one ends at range (see the cascades comment above); past
// CASCADE_NEAR_RANGE cascade 0 ends where it ends at that range and the ratio stretches to reach the range.
R3D_SunCascade R3D_GetSunCascade(float range, int cascades, int k)
{
    R3D_SunCascade g = { 0 };
    if (cascades <= 1) {
        TileReach(range, &g.hxy, &g.hz, &g.radius, &g.halfDepth);
        g.end = range;
        g.hyst = TILE_HYSTERESIS;
        return g;
    }
    if (range <= CASCADE_NEAR_RANGE) {
        g.end = range * powf(1.8f, (float)(k + 1 - cascades));
    } else {
        float first = CASCADE_NEAR_RANGE * powf(1.8f, (float)(1 - cascades));
        g.end = k == cascades - 1 ? range : first * powf(range / first, (float)k / (float)(cascades - 1));
    }
    float reach = (0.45f - 0.2f * g.end / range) * g.end;
    g.radius = (g.end + reach) / (1.0f - 2.0f * SHADOW_EDGE_FADE);
    g.halfDepth = g.radius + 0.5f * TILE_Z_EXTENSION;
    g.hxy = g.radius * (1.0f - 2.0f * SHADOW_EDGE_FADE) - g.end;      // = reach
    g.hz = g.halfDepth * (1.0f - 2.0f * SHADOW_EDGE_FADE) - g.end;
    // (cells stay smaller than the reach: a short cascade's hysteresis must not eat its cell)
    g.hyst = fminf(TILE_HYSTERESIS, 0.25f * g.hxy);
    return g;
}

// The grid is laid out so `home` sits on a cell boundary in light-space y and in the
// middle of a cell in x and z (for the monolith map, home (10, 38, 2) puts the eye positions
// of all 7 viewpoints and all verification shots into two cells, i.e. the two cached tiles).
// Picks the tile that covers everything within `range` of `eye` and returns its index
// (= which of the shadow maps to push: slot 2k or 2k+1 for cascade k; slots 1: always 2k, SunSlots). *render is set when that tile must be
// (re)drawn this frame, with t->tile[index].viewProj. Depends only on the eye position,
// never on the view direction; tiles are dropped when `version` (or the layout) changes.
int R3D_SelectSunTile(R3D_SunTiles *t, int cascades, int k, int slots, Vector3 sunDir, float range, int mapSize,
                               Vector3 home, Vector3 eye, unsigned int version, bool *render)
{
    Vector3 dir = Vector3Normalize(sunDir), right, up;
    LightBasis(dir, &right, &up);
    R3D_SunCascade g = R3D_GetSunCascade(range, cascades, k);
    float hxy = g.hxy, hz = g.hz, radius = g.radius, halfDepth = g.halfDepth;
    float cellXY = 2.0f * (hxy - g.hyst), cellZ = 2.0f * (hz - g.hyst);

    // New map, settings or cascade count: every tile is stale (keyed on the scene version). Cascade 0 is
    // asked first each frame, so only its call finds the state changed; the others then see it as is
    if (t->version != version || t->range != range || t->mapSize != mapSize || t->cascades != cascades ||
        !Vector3Equals(t->home, home)) {
        R3D_ForgetSunTiles(t);
        t->version = version;
        t->range = range;
        t->mapSize = mapSize;
        t->cascades = cascades;
        t->home = home;
    }

    Vector3 ls = { Vector3DotProduct(eye, right), Vector3DotProduct(eye, up), Vector3DotProduct(eye, dir) };
    Vector3 origin = { Vector3DotProduct(home, right) - 0.5f * cellXY, Vector3DotProduct(home, up) - cellXY,
                       Vector3DotProduct(home, dir) - 0.5f * cellZ };
    float texel = 2.0f * radius / (float)mapSize;

    // Keep a cached tile while the eye is within its reach (the current one first, so
    // the eye doesn't flip between overlapping tiles)
    int first = 2 * k, pick = -1;
    for (int j = -1; j < slots && pick < 0; j++) {
        int i = (j < 0) ? t->current[k] : first + j;
        if (i < 0 || !t->tile[i].valid || i >= first + slots) continue;     // (one slot: the other is the fog bake's)
        const int *key = t->tile[i].key;
        float cx = origin.x + (key[0] + 0.5f) * cellXY, cy = origin.y + (key[1] + 0.5f) * cellXY;
        float cz = origin.z + (key[2] + 0.5f) * cellZ;
        if (fabsf(ls.x - cx) <= hxy && fabsf(ls.y - cy) <= hxy && fabsf(ls.z - cz) <= hz) pick = i;
    }

    *render = false;
    if (pick < 0) {
        // The eye's cell, into the least recently used slot
        int key[3] = { CellKey((ls.x - origin.x) / cellXY), CellKey((ls.y - origin.y) / cellXY),
                       CellKey((ls.z - origin.z) / cellZ) };
        pick = first;
        int other = first + 1;
        if (slots < 2) {}       // (one tile: it moves on with the eye)
        else if (!t->tile[other].valid && t->tile[pick].valid) pick = other;
        else if (t->tile[other].valid == t->tile[pick].valid && t->tile[other].lastUsed < t->tile[pick].lastUsed) pick = other;

        // R3D's matrix layout: ortho box around the centre, snapped to whole texels in
        // x/y (the same lattice R3D's fit snaps to), depth window centred on the cell
        float cx = floorf((origin.x + (key[0] + 0.5f) * cellXY) / texel) * texel;
        float cy = floorf((origin.y + (key[1] + 0.5f) * cellXY) / texel) * texel;
        float cz = origin.z + (key[2] + 0.5f) * cellZ;
        Vector3 center = Vector3Add(Vector3Add(Vector3Scale(right, cx), Vector3Scale(up, cy)), Vector3Scale(dir, cz));
        Vector3 lightEye = Vector3Subtract(center, Vector3Scale(dir, halfDepth));
        Matrix view = MatrixLookAt(lightEye, center, up);
        Matrix proj = MatrixOrtho(-radius, radius, -radius, radius, 0.0f, 2.0f * halfDepth);

        R3D_SunTile *tile = &t->tile[pick];
        tile->valid = true;
        memcpy(tile->key, key, sizeof(key));
        tile->viewProj = MatrixMultiply(view, proj);
        t->renders++;
        *render = true;
    }

    t->tile[pick].lastUsed = ++t->useCount;
    t->current[k] = pick;
    return pick;
}

// Orthographic light-space matrix whose box covers `region` (plus `margin` m on every
// side; casters toward the sun are pancaked onto its near plane), for the fog bake and the
// far map. square: the box's width and height are made equal (square texels); halfOut (NULL:
// not wanted): the box's half sizes across, up and along the sun. beyond: how many metres further the box
// reaches along the sun, for shadows that fall on ground outside the region
Matrix R3D_GetSunBoxMatrix(Vector3 sunDir, BoundingBox region, float margin, bool square, float beyond, Vector3 *halfOut)
{
    Vector3 dir = Vector3Normalize(sunDir), right, up;
    LightBasis(dir, &right, &up);
    Vector3 lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < 8; i++) {
        Vector3 p = { (i & 1) ? region.max.x : region.min.x, (i & 2) ? region.max.y : region.min.y,
                      (i & 4) ? region.max.z : region.min.z };
        Vector3 l = { Vector3DotProduct(p, right), Vector3DotProduct(p, up), Vector3DotProduct(p, dir) };
        lo = Vector3Min(lo, l);
        hi = Vector3Max(hi, l);
    }
    hi.z += beyond;
    Vector3 half = Vector3Add(Vector3Scale(Vector3Subtract(hi, lo), 0.5f), (Vector3){ margin, margin, margin });
    if (square) half.x = half.y = fmaxf(half.x, half.y);
    if (halfOut) *halfOut = half;
    Vector3 mid = Vector3Scale(Vector3Add(hi, lo), 0.5f);
    Vector3 center = Vector3Add(Vector3Add(Vector3Scale(right, mid.x), Vector3Scale(up, mid.y)), Vector3Scale(dir, mid.z));
    Matrix view = MatrixLookAt(Vector3Subtract(center, Vector3Scale(dir, half.z)), center, up);
    Matrix proj = MatrixOrtho(-half.x, half.x, -half.y, half.y, 0.0f, 2.0f * half.z);
    return MatrixMultiply(view, proj);
}

#define SUN_FAR_MARGIN      2.0f    // m around the content bounds
// The far map serves the last cascade too while its texels are at most SUN_FAR_TAKEOVER times that cascade's
// and SUN_FAR_TEXEL metres, and a step of its 16-bit depth is at most SUN_FAR_STEP metres
#define SUN_FAR_TAKEOVER    2.1f
#define SUN_FAR_TEXEL       0.15f
#define SUN_FAR_STEP        0.02f

Matrix R3D_GetSunFarMatrix(Vector3 sunDir, const R3D_SunFarPlan *plan, Vector3 *half)
{
    return R3D_GetSunBoxMatrix(sunDir, plan->box, SUN_FAR_MARGIN, true, plan->beyond, half);
}

// Whether the far map can serve the last cascade too: fills low, beyond and takes of a plan whose box holds every
// caster (also ground that rises above the lowest ground); ground: the lowest height a shadow can fall on. In depth
// it then reaches all the way down to there, however low the sun. Where that makes it too coarse: takes is false
void R3D_FitSunFarPlan(R3D_SunFarPlan *plan, Vector3 sunDir, float range, float ground)
{
    int c = R3D_GetSunCascadeCount();
    float fall = fabsf(Vector3Normalize(sunDir).y);
    plan->takes = false;
    if (c < 2 || !(range > 0.0f) || !(fall > 0.001f)) return;
    plan->low = fminf(plan->box.min.y, ground);
    plan->beyond = (plan->box.max.y - plan->low) / fall;
    Vector3 half;
    R3D_GetSunFarMatrix(sunDir, plan, &half);
    plan->takes = half.x <= SUN_FAR_TAKEOVER * R3D_GetSunCascade(range, c, c - 1).radius &&
                  2.0f * half.x <= SUN_FAR_TEXEL * (float)R3D_GetShadowLayerSize(R3D_LIGHT_DIR) && 2.0f * half.z <= SUN_FAR_STEP * 65536.0f;
}

// The settings of one of the sun's maps (R3D_TuneSunMap, R3D_TuneSunFarMap). A scene's softness and biases are tuned
// for one map of tuned->mapSize texels over the fit of min(range, CASCADE_NEAR_RANGE)
void R3D_TuneSunMap(R3D_ShadowMap *m, const R3D_SunTuning *tuned, int cascade, float range)
{
    m->softness = tuned->softness;
    m->depthBias = tuned->depthBias;
    m->slopeBias = tuned->slopeBias;
    int size = R3D_GetShadowLayerSize(R3D_LIGHT_DIR), cascades = R3D_GetSunCascadeCount();
    if (cascade >= 0 && cascades >= 2 && size > 0) {
        // The biases are tuned for tuned->mapSize texels over 2 Rref (the one-map fit of range) and a depth window
        // Wref = 2 Rref + zExtension. A cascade's texels are 2 R / size, its window 2 R + zExtension, and the
        // bias is metres scaled to the window: all three ratios multiply
        // (past CASCADE_NEAR_RANGE the reference stays the one map of that range: a longer range keeps the
        // near penumbra and biases in metres)
        float rRef = FitRadius(fminf(range, CASCADE_NEAR_RANGE), TILE_FIT_FOVY, TILE_FIT_ASPECT);
        float wRef = 2.0f * rRef + TILE_Z_EXTENSION;
        float rk = R3D_GetSunCascade(range, cascades, cascade).radius, wk = 2.0f * rk + TILE_Z_EXTENSION;
        float texelRatio = (rk / rRef) * ((float)tuned->mapSize / (float)size);      // cascade texel / the one map's
        // tuned->softness counts texels of the one map of tuned->mapSize over 2 Rref: the cascade's PCF radius is the
        // same width in metres, so the soft edge doesn't change with the eye distance or the cascade count
        m->softness /= texelRatio;
        // The bias covers the receiver's depth change across a texel and across the PCF radius: in metres
        // never below the one map's (the radius is as wide), larger where the cascade's texels are larger.
        // Scaled down with the texels, a near cascade's wide radius shadowed its own sunlit floor
        float scale = fmaxf(1.0f, texelRatio) * (wRef / wk);
        m->depthBias *= scale;
        m->slopeBias *= scale;
        return;
    }
    // A smaller map (a quality setting) has larger texels and so larger depth steps across a texel on sloped
    // receivers: scale both biases with the texel size, or low sun angles show acne stripes on flat tops.
    if (size > 0 && size < tuned->mapSize) {
        float k = (float)tuned->mapSize / (float)size;
        m->depthBias *= k;
        m->slopeBias *= k;
    }
}

// The cascades' rules for the far map's texels over 2 half.x and its depth window 2 half.z, with a PCF radius of
// at least SUN_FAR_MIN_SOFTNESS of its texels (the softness in metres would be a fraction of one)
#define SUN_FAR_MIN_SOFTNESS 1.5f

void R3D_TuneSunFarMap(R3D_ShadowMap *m, const R3D_SunTuning *tuned, Vector3 half, float range)
{
    int size = R3D_GetShadowLayerSize(R3D_LIGHT_DIR);
    float rRef = FitRadius(fminf(range, CASCADE_NEAR_RANGE), TILE_FIT_FOVY, TILE_FIT_ASPECT);
    float wRef = 2.0f * rRef + TILE_Z_EXTENSION, wFar = fmaxf(2.0f * half.z, 1.0f);
    float texelRatio = size > 0 ? (half.x / rRef) * ((float)tuned->mapSize / (float)size) : 1.0f;
    m->softness = fmaxf(tuned->softness / texelRatio, SUN_FAR_MIN_SOFTNESS);
    float scale = fmaxf(1.0f, texelRatio) * (wRef / wFar);
    m->depthBias = tuned->depthBias * scale;
    m->slopeBias = tuned->slopeBias * scale;
}

void R3D_UnloadSunMaps(R3D_ShadowMap maps[R3D_SUN_TILE_MAX])
{
    for (int i = 0; i < R3D_SUN_TILE_MAX; i++)
        if (maps[i].handle) R3D_UnloadShadowMap(maps[i]);
    memset(maps, 0, R3D_SUN_TILE_MAX * sizeof(maps[0]));
}

// Camera-fitted map, re-rendered only when the cached one no longer covers the view
// (the path before the static tiles, and the only one with upstream R3D).
// R3D keeps the light-space matrix next to the cached map (R3D_PushLightEx(...,
// updateShadow = false)), so a reused map is always sampled consistently; the only risk
// is coverage. R3D's fit (light_dir_view_proj) uses a radius that depends only on range,
// fov and aspect and snaps the centre to whole texels, so every fit lays the same
// world-space texel grid. Shadow results can only differ through R3D's fades: edgeFade
// (outer SHADOW_EDGE_FADE of the map; 5% upstream, before R3D patch 7) times distFade
// (distance from the eye 75%..100% of range; R3D patch 4, view depth upstream). So the
// map is reused while, at every point of the view frustum within range, the cached map's
// fade is within SHADOW_REUSE_EPS of what a freshly fitted map would give. With upstream
// R3D the checks are slightly off (edge fade and depth-based distFade), which only costs
// image accuracy at the map edge, never correctness of the cached matrix.

#define SHADOW_REUSE_EPS    (1.0f / 255.0f)   // below 8-bit visibility

// Replicates R3D's light_dir_view_proj(): ortho box around the bounding sphere
// of the camera frustum out to `range`, centre snapped to texels.
static Matrix FitToCamera(Vector3 dir, float range, Camera3D cam, float aspect, int mapSize)
{
    float camNear = range / 1000.0f, camFar = range;
    float radius = FitRadius(range, cam.fovy, aspect);

    Vector3 forward = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    Vector3 center = Vector3Add(cam.position, Vector3Scale(forward, (camNear + camFar) * 0.5f));

    Vector3 lightRight, lightUp;
    LightBasis(dir, &lightRight, &lightUp);

    float texel = radius * 2.0f / (float)mapSize;
    float cx = floorf(Vector3DotProduct(center, lightRight) / texel) * texel;
    float cy = floorf(Vector3DotProduct(center, lightUp) / texel) * texel;
    float cz = Vector3DotProduct(center, dir);
    Vector3 snapped = Vector3Add(Vector3Add(Vector3Scale(lightRight, cx), Vector3Scale(lightUp, cy)), Vector3Scale(dir, cz));

    const float zExtension = 100.0f;
    Vector3 eye = Vector3Subtract(snapped, Vector3Scale(dir, radius + zExtension));
    Matrix view = MatrixLookAt(eye, snapped, lightUp);
    Matrix proj = MatrixOrtho(-radius, radius, -radius, radius, 0.0f, zExtension + radius * 2.0f);
    return MatrixMultiply(view, proj);
}

// GLSL smoothstep, also valid for edge0 > edge1 as R3D uses it
static float SmoothStep(float e0, float e1, float x)
{
    float t = Clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// R3D's edgeFade (L_SampleShadowDir in r3d/shaders/include/wrap/light.glsl)
static float ShadowEdgeFade(Matrix viewProj, Vector3 p)
{
    Vector3 c = Vector3Transform(p, viewProj);   // ortho: w = 1
    Vector3 uv = { c.x * 0.5f + 0.5f, c.y * 0.5f + 0.5f, c.z * 0.5f + 0.5f };
    float d = fminf(fminf(fminf(uv.x, 1.0f - uv.x), fminf(uv.y, 1.0f - uv.y)), fminf(uv.z, 1.0f - uv.z));
    return SmoothStep(0.0f, SHADOW_EDGE_FADE, d);
}

// Decides whether the camera-fitted sun shadow map must be re-rendered this frame
bool R3D_UpdateSunFit(R3D_SunFit *c, Vector3 sunDir, float range, Camera3D cam, float aspect,
                                 int mapSize, unsigned int version)
{
    Matrix fresh = FitToCamera(sunDir, range, cam, aspect, mapSize);
    bool update = !c->valid || c->aspect != aspect || c->range != range || c->version != version;

    // Sample the view frustum out to range: depth slices x a grid across each slice
    // (every point within `range` of the eye has a view depth below `range`)
    Vector3 f = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    Vector3 r = Vector3Normalize(Vector3CrossProduct(f, cam.up));
    Vector3 u = Vector3CrossProduct(r, f);
    float tanH = tanf(cam.fovy * DEG2RAD * 0.5f);
    enum { SLICES = 48, GX = 33, GY = 17 };
    for (int k = 0; k <= SLICES && !update; k++) {
        float camNear = (float)rlGetCullDistanceNear();   // the near plane R3D_CameraFromRL uses
        float z = camNear + (range - camNear) * k / SLICES;
        if (z >= range) continue;
        Vector3 sliceCenter = Vector3Add(cam.position, Vector3Scale(f, z));
        for (int j = 0; j < GY && !update; j++)
            for (int i = 0; i < GX; i++) {
                float x = (2.0f * i / (GX - 1) - 1.0f) * z * tanH * aspect;
                float y = (2.0f * j / (GY - 1) - 1.0f) * z * tanH;
                Vector3 p = Vector3Add(sliceCenter, Vector3Add(Vector3Scale(r, x), Vector3Scale(u, y)));
                // R3D's distFade (by distance from the eye, see above)
                float distFade = SmoothStep(range, range * 0.75f, Vector3Distance(p, cam.position));
                if (distFade <= 0.0f) continue;
                float loss = ShadowEdgeFade(fresh, p) - ShadowEdgeFade(c->viewProj, p);
                if (distFade * loss > SHADOW_REUSE_EPS) { update = true; break; }
            }
    }

    if (update) *c = (R3D_SunFit){ true, fresh, aspect, range, version };
    return update;
}
