/* r3d_sun_cache.h -- R3D Sun Shadow Cache
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// The sun's shadow maps of a scene that mostly stands still: drawn once, kept, and drawn again only where something
// changed. Three ways to lay them out (R3D_SunShadowMode), a far map past the range, overlays for objects that move,
// and the fog's sun visibility, whose bake borrows one of the maps. The layout's arithmetic is in r3d_sun_shadow.h.
//
// The caller has a version number of its scene. What is kept belongs to one version; a new one makes all of it stale,
// unless R3D_CarrySunShadows says which boxes of the world changed.
#ifndef R3D_SUN_CACHE_H
#define R3D_SUN_CACHE_H

#include "./r3d_sun_shadow.h"
#include "./r3d_quality.h"
#include "./r3d_draw.h"
#include <stdbool.h>
#include <stddef.h>

#define R3D_SUN_OVERLAY_FIT (R3D_SUN_TILE_MAX)          // overlayOf: drawn over the camera-fitted map
#define R3D_SUN_OVERLAY_FAR (R3D_SUN_TILE_MAX + 1)      // ... over the far map

typedef struct {
    R3D_ShadowMap map[R3D_SUN_TILE_MAX];        // one per tile ([0] for the other modes), loaded when first needed
    R3D_SunTiles tiles;
    R3D_SunFit fit;                             // the camera-fitted map
    int slots;                                  // tiles per cascade of the last push

    // The movers' maps, one per cascade: the static depth plus the movers, loaded when one first reaches the cascade's map
    R3D_ShadowMap overlay[R3D_SUN_CASCADE_MAX];
    bool overlayLoaded[R3D_SUN_CASCADE_MAX];
    int overlayOf[R3D_SUN_CASCADE_MAX];         // the tile it was last drawn over, or R3D_SUN_OVERLAY_...; -1: none

    // The far map: one layer over everything, for what lies past the cascades' range
    R3D_ShadowMap far;
    bool farLoaded, farFailed;
    bool farValid;                              // drawn for farVersion, farDir, farRange and farPlan
    unsigned int farVersion;
    Vector3 farDir;
    float farRange;
    R3D_SunFarPlan farPlan;
    bool farLeft;                               // a mover left what it covers since it was fitted: it doesn't serve the last cascade
    Vector3 farHalf;                            // its box in light space: half width, half height, half depth
    Matrix farViewProj;

    unsigned int fogVersion;                    // the version the fog volume was baked for, 0: none
} R3D_SunShadows;

// The maps of a scene that isn't shown now, and what they held when it last was (R3D_SaveSunState). Start zeroed, with
// R3D_ClearSunTiles(&state.tiles)
typedef struct {
    R3D_ShadowMap map[R3D_SUN_TILE_MAX];
    R3D_SunTiles tiles;
    R3D_SunFit fit;
    bool saved, tilesValid, fitValid;           // ever saved; up to date then
} R3D_SunState;

// Objects that move: drawn into the overlays, never into the kept maps. Both box arrays may be fields of larger
// records (stride in bytes, 0: packed)
typedef struct {
    int count;                                  // 0: nothing moves
    const BoundingBox *bounds;                  // where each stands now
    size_t boundsStride;
    const BoundingBox *swept;                   // what each covered since the last frame, for those that moved
    const unsigned char *moved;                 // which did
    bool anyMoved;
    bool drawn;                                 // their draws exist (else they cast no shadow yet)
    R3D_Layer layer;                            // the layer only they are on
} R3D_ShadowMovers;

// What one push needs to know
typedef struct {
    R3D_Light sun;
    R3D_SunTuning tuning;
    R3D_SunShadowMode mode;
    bool far;                                   // wants the far map (tiles only)
    bool compact;                               // one tile per cascade where that works (tiles only)
    bool otherEyes;                             // pictures from other eyes are drawn too (R3D_SunPush.still)
    bool fogSlot;                               // the fog's sun visibility is baked: keep a map for it
    bool still;                                 // this picture shows only what stands still, from another eye (a probe's)
    R3D_Layer staticLayers;                     // the casters that stand still (0: every layer)
    const R3D_ShadowMovers *movers;             // or NULL
    Camera3D camera;
    float aspect;
    Vector3 home;                               // the eye position the tile grid is laid out for
    unsigned int version;                       // the scene's
    R3D_ShadowMap *owner;                       // R3D_SUN_TILE_MAX maps that get a copy of each newly loaded one, or NULL
} R3D_SunPush;

typedef struct {
    int drawn;                                  // kept maps drawn this time
    bool overlay;                               // an overlay was drawn
} R3D_SunPushResult;

#ifdef __cplusplus
extern "C" {
#endif

// Two scenes that take turns, each with tiles and a camera-fitted map of its own (the overlays and the far map are shared).
// Saves what the cache holds; version: the scene's now
R3DAPI void R3D_SaveSunState(const R3D_SunShadows *c, unsigned int version, R3D_SunState *state);

// Goes on with these maps (R3D_SUN_TILE_MAX) and what `state` says they hold, as of `version` (NULL: nothing)
R3DAPI void R3D_UseSunState(R3D_SunShadows *c, const R3D_ShadowMap *maps, const R3D_SunState *state, unsigned int version);

// As R3D_CarrySunShadows, for the tiles and the camera-fitted map only
R3DAPI int R3D_CarrySunTiles(R3D_SunShadows *c, unsigned int from, unsigned int to, const BoundingBox *boxes, int count);

// Nothing kept and nothing loaded (a new cache)
R3DAPI void R3D_InitSunShadows(R3D_SunShadows *c);

// The tiles and the camera-fitted map are stale (another mode drew into the maps); the maps stay loaded
R3DAPI void R3D_ForgetSunShadows(R3D_SunShadows *c);

// The same, and the next push chooses its tiles as the first one does
R3DAPI void R3D_ClearSunShadows(R3D_SunShadows *c);

// Unloads the far map and the overlays and forgets everything. The tiles' maps are the caller's to unload
// (R3D_UnloadSunMaps: several caches may share them); `map` is cleared
R3DAPI void R3D_UnloadSunShadows(R3D_SunShadows *c);

// These boxes of the world changed (count -1: all of it): the kept maps they reach are stale. How many became so
R3DAPI int R3D_TouchSunShadows(R3D_SunShadows *c, const BoundingBox *boxes, int count);

// The scene went from version `from` to `to`, and only these boxes changed: what they don't reach is kept for `to`.
// far: what the far map has to cover now (NULL: no more than before). Not the fog (R3D_IsSunFogKept)
R3DAPI int R3D_CarrySunShadows(R3D_SunShadows *c, unsigned int from, unsigned int to, const BoundingBox *boxes, int count,
                               const R3D_SunFarPlan *far);

// Whether the far map must be fitted before the next push: then R3D_FitSunFar with a plan for the scene as it is now
R3DAPI bool R3D_IsSunFarStale(const R3D_SunShadows *c, R3D_Light sun, unsigned int version);
R3DAPI void R3D_FitSunFar(R3D_SunShadows *c, R3D_Light sun, const R3D_SunFarPlan *plan, unsigned int version);

// Tiles per cascade for this push when the far map serves the last cascade (farServes) or doesn't, and whether tile
// slot i then has a map of its own, with `near` cascades on tiles
R3DAPI int R3D_GetSunSlots(const R3D_SunPush *push, bool farServes);
R3DAPI bool R3D_IsSunSlotUsed(int slots, int near, int i, bool fogSlot);

// Pushes the sun with its shadow maps, between R3D_Begin and R3D_End; draws those that are missing or stale.
// farFitted: R3D_FitSunFar was called for this push
R3DAPI R3D_SunPushResult R3D_PushSunShadows(R3D_SunShadows *c, const R3D_SunPush *push, bool farFitted);

// Bakes the fog's sun visibility over `region` into a map this frame doesn't sample
R3DAPI void R3D_BakeSunFog(R3D_SunShadows *c, R3D_Light sun, const R3D_SunTuning *tuning, R3D_SunShadowMode mode,
                           R3D_Layer staticLayers, BoundingBox region, float voxel, int subsamples, unsigned int version);

// Whether these changed boxes leave the baked fog of `region` as it is
R3DAPI bool R3D_IsSunFogKept(Vector3 sunDir, BoundingBox region, const BoundingBox *boxes, int count);

// Drops the baked fog
R3DAPI void R3D_ClearSunFog(R3D_SunShadows *c);

// Whether box b reaches the square of a directional shadow map (its depth ignored: casters toward the light count)
R3DAPI bool R3D_IsBoxInSunMap(BoundingBox b, Matrix viewProj);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
