/* r3d_sun_shadow.h -- R3D Sun Shadow Layout
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Where the sun's shadow maps lie: world-fixed tiles per cascade, a map over the whole scene, or one fitted to the
// camera. It only decides and computes: the maps are R3D's, and the caller draws them (R3D_PushLightFixedShadow).
#ifndef R3D_SUN_SHADOW_H
#define R3D_SUN_SHADOW_H

#include "./r3d_lighting.h"
#include "./r3d_platform.h"
#include <raylib.h>
#include <stdbool.h>

#define R3D_SUN_CASCADE_MAX 4                           // most cascades (R3D_HINT_SHADOW_DIR_CASCADES)
#define R3D_SUN_TILE_MAX    (2 * R3D_SUN_CASCADE_MAX)   // two tiles (directional layers) per cascade

// The sun's far shadow map: the box it is laid over, how far its depth reaches past it along the light, the
// lowest height a shadow can fall on, and whether it serves the last cascade too (R3D_FitSunFarPlan)
typedef struct { BoundingBox box; float beyond, low; bool takes; } R3D_SunFarPlan;

typedef struct {
    bool valid;             // rendered for the current scene version and settings
    int key[3];             // tile cell in light space
    Matrix viewProj;        // light-space matrix the tile is rendered (and sampled) with
    unsigned int lastUsed;  // for least-recently-used replacement
} R3D_SunTile;

// Slots 2k and 2k+1 are cascade k's tiles (`cascades` is the count the layout was made for)
typedef struct {
    R3D_SunTile tile[R3D_SUN_TILE_MAX];
    int current[R3D_SUN_CASCADE_MAX];   // slot used last frame per cascade, -1 = none yet
    unsigned int useCount;
    unsigned int version;   // scene version the tiles were rendered for
    float range;            // settings the tiles were laid out for
    int mapSize;
    int cascades;
    Vector3 home;
    int renders;            // tile renders so far (log)
} R3D_SunTiles;

typedef struct {
    bool valid;
    Matrix viewProj;        // our copy of the light-space matrix R3D cached with the map
    float aspect;           // fit inputs that change the radius, i.e. the texel grid
    float range;
    unsigned int version;
} R3D_SunFit;

// A cascade's fit: `end` is the eye distance up to which the shaders use it; hxy, hz, radius and halfDepth
// are its tile (the light-space reach and the ortho box), hyst the cell hysteresis (see R3D_SelectSunTile)
typedef struct {
    float end, hxy, hz, radius, halfDepth, hyst;
} R3D_SunCascade;

// What a scene's softness (texels) and biases are tuned for: one map of mapSize texels
typedef struct {
    float softness, depthBias, slopeBias;
    int mapSize;
} R3D_SunTuning;

#ifdef __cplusplus
extern "C" {
#endif

// The cascades R3D allocated (R3D_HINT_SHADOW_DIR_CASCADES)
R3DAPI int R3D_GetSunCascadeCount(void);

// Tile slots in use: two per cascade
R3DAPI int R3D_GetSunTileCount(void);

// Every tile is stale and none is in use
R3DAPI void R3D_ForgetSunTiles(R3D_SunTiles *t);

// No tiles, none in use (a new scene)
R3DAPI void R3D_ClearSunTiles(R3D_SunTiles *t);

// Cascade k of `cascades` for the sun's range
R3DAPI R3D_SunCascade R3D_GetSunCascade(float range, int cascades, int k);

// The slot (2k or 2k + 1; slots 1: always 2k) of the tile of cascade k that covers everything within the range of `eye`.
// *render: it must be drawn this frame, with t->tile[slot].viewProj. `home`: the eye position the grid is laid out for.
// A changed version, range, map size, cascade count or home makes every tile stale
R3DAPI int R3D_SelectSunTile(R3D_SunTiles *t, int cascades, int k, int slots, Vector3 sunDir, float range, int mapSize,
                               Vector3 home, Vector3 eye, unsigned int version, bool *render);

// A light matrix whose box covers `region` plus `margin` on every side. square: equal width and height; beyond: how much
// further it reaches along the sun; halfOut (or NULL): its half sizes
R3DAPI Matrix R3D_GetSunBoxMatrix(Vector3 sunDir, BoundingBox region, float margin, bool square, float beyond, Vector3 *halfOut);

// The same for the far map
R3DAPI Matrix R3D_GetSunFarMatrix(Vector3 sunDir, const R3D_SunFarPlan *plan, Vector3 *half);

// Whether the far map can serve the last cascade too: fills low, beyond and takes of a plan whose box holds every caster;
// ground: the lowest height a shadow can fall on
R3DAPI void R3D_FitSunFarPlan(R3D_SunFarPlan *plan, Vector3 sunDir, float range, float ground);

// Softness and biases of a map, as wide in metres as in the one tuned for. cascade: whose tile it is, -1: a single map
R3DAPI void R3D_TuneSunMap(R3D_ShadowMap *m, const R3D_SunTuning *tuned, int cascade, float range);

// The same for the far map; half: from R3D_GetSunFarMatrix
R3DAPI void R3D_TuneSunFarMap(R3D_ShadowMap *m, const R3D_SunTuning *tuned, Vector3 half, float range);

// Unloads those that exist and clears them all
R3DAPI void R3D_UnloadSunMaps(R3D_ShadowMap maps[R3D_SUN_TILE_MAX]);

// Whether the map fitted to the camera must be drawn again (with c->viewProj)
R3DAPI bool R3D_UpdateSunFit(R3D_SunFit *c, Vector3 sunDir, float range, Camera3D cam, float aspect,
                                 int mapSize, unsigned int version);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
