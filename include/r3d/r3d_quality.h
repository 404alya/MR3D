/* r3d_quality.h -- R3D Quality Presets and Render Settings
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#ifndef R3D_QUALITY_H
#define R3D_QUALITY_H

#include "./r3d_core.h"
#include "./r3d_platform.h"
#include <stdbool.h>

typedef enum {
    R3D_SUN_SHADOW_TILES = 0,    // static world-fixed tiles, drawn once per map load
    R3D_SUN_SHADOW_CAMERA,       // R3D's camera-fitted map, re-rendered when it no longer covers the view
    R3D_SUN_SHADOW_ALWAYS,       // camera-fitted, re-rendered every frame
} R3D_SunShadowMode;

// Render switches that are not part of a scene. R3D_ApplyQuality sets them from a quality preset
typedef struct {
    bool sunOff;            // default false; true: the sun isn't pushed (an editor's toggle)
    R3D_SunShadowMode shadowMode;   // default R3D_SUN_SHADOW_TILES
    float fogCacheVoxel;    // > 0: bake the fog's sun visibility, 0 = off (default)
    int fogCacheSub;        // subsamples^3 per voxel, default 2
    bool depthPrepass;      // default true: R3D_SetDepthPrepass (R3D-global)
    // Trade-offs (they change the image; the defaults keep the full-quality look):
    float renderScale;      // 1 (default): R3D renders at the output size. 0.25..1: at that fraction
                            // of it, upscaled with `upscale` (see R3D_ApplyRenderResolution)
    R3D_UpscaleMode upscale;    // filter for renderScale < 1, default R3D_UPSCALE_BICUBIC
    float aoVolumeVoxel;    // > 0: bake a world-space occlusion volume of the boxes (voxel size in m,
                            // 0.25..4) once per map load and darken the ambient light with it
                            // ; usually with SSAO + SSIL off,
                            // which it replaces. 0 = off (default)
    float aoVolumeIntensity;    // strength of that occlusion, default 1
    // Sun shadow overrides (quality settings; the defaults keep the map's):
    bool sunShadow;         // default true; false = the sun is pushed without a shadow map
    bool sunShadowFar;      // default true: past sun.range one map of the whole content shadows the sun-lit
                            // surfaces (R3D patch 50; the tiles mode; one more shadow
                            // layer of VRAM, drawn once per load). false: no sun shadows past the range
    bool sunShadowCompact;  // default false; true: about half the VRAM for the sun's shadow maps (tiles mode): one tile per cascade instead of two, and the far map
                            // serves the last cascade too where it holds every caster and is fine
                            // enough (reflection probes are then lit through it), with slightly
                            // softer shadow edges there. false: two tiles per cascade, which draws fewer tiles
                            // again when the eye goes back and forth over a cell border
    float shadowRange;      // > 0: shadow distance in m (10..2000) instead of the map's sun.range; 0 = the map's
    float shadowSoftness;   // > 0: PCF softness instead of the map's sun.softness; 0 = the map's
    // Level of detail of the merged box meshes (and, later, of models): far from the camera a map's
    // boxes are drawn from coarser meshes that leave out boxes too small to be seen. Nothing is left
    // out whose size on screen is more than this many pixels (the render height and the camera's fovy
    // of the last frame). Shadows are always cast by the full geometry. 1 = default, 0 = always
    // the full geometry. Needs R3D patch 30: upstream R3D always draws it all.
    float lodPixels;
    // Level 0 of the merged boxes streamed (true): only what is near enough to be drawn or to cast into
    // the sun's shadows is in video memory, built a few a frame as the camera moves; the levels draw the
    // rest. false: all of it. streamBudgetMB > 0 caps what is kept (0: by distance only)
    bool streaming;
    int streamBudgetMB;
    // Textures streamed (default false): of the textures in the map's pack only the levels that can be seen from
    // here are in video memory, read from the pack as the camera moves; the picture is the same once they are there
    // . Whole at any time: textures of materials with a surface shader or paint, of
    // movable unitsand what isn't in the pack. textureBudgetMB caps the pack's textures
    // (what is needed least gets blurrier); 0: half of the video memory where the driver says how much there is, else
    // 1024. No effect without a pack, on a GPU without BC7, on the web and on phones, and after a live edit until the
    // next load. Off again: the next frame loads all
    bool textureStreaming;
    int textureBudgetMB;
    int effectDetail;       // how much of a map's own effects is drawn: 1 least, 2, 3 (default) all. The map's
                            // code reads it ("Map code" below)
    int fogBankSteps;       // steps of a view ray through the fog banks (4..128, 0 = 18): fewer cost less and
                            // are grainier
    bool probesOff;         // no reflection probes: neither taken nor shown
    bool occlusion;         // default true: what stands completely behind the map's large boxes isn't drawn for
                            // the camera (its shadows stay). Changes no pixel
} R3D_RenderSettings;

typedef enum {
    R3D_QUALITY_POTATO = 0, R3D_QUALITY_LOW, R3D_QUALITY_MEDIUM, R3D_QUALITY_HIGH, R3D_QUALITY_ULTRA, R3D_QUALITY_CUSTOM
} R3D_QualityLevel;

// Screen-space AO / indirect light: what the map sets up (full), less of it, or the baked volume
typedef enum {
    R3D_AO_FULL = 0,         // the map's SSAO + SSIL
    R3D_AO_SSAO,             // SSIL off
    R3D_AO_LITE,             // SSIL off, SSAO 8 samples
    R3D_AO_BAKED,            // SSAO + SSIL off, the baked occlusion volume instead
    R3D_AO_OFF,              // SSAO + SSIL off
} R3D_AoMode;

typedef struct {
    // Resolution and anti-aliasing
    float renderScale;              // 0.25..1 (R3D_RenderSettings.renderScale)
    R3D_UpscaleMode upscale;
    R3D_AntiAliasingMode antiAliasing;  // default FXAA
    // Sun shadow
    bool sunShadow;
    bool sunShadowFar;              // the far map past the range (R3D_RenderSettings.sunShadowFar)
    bool sunShadowCompact;          // fewer shadow layers (R3D_RenderSettings.sunShadowCompact)
    int shadowSize;                 // px, 0 = the map's shadow.size (an R3D init hint, see above)
    int shadowCascades;             // 1..4, 0 = the map's shadow.cascades (an R3D init hint): fewer cascades
                                    // cost less per pixel, near shadows get coarser
    int shadowTaps;                 // 8, 16 or 32 (0 = 16): the PCF taps of a cascade whose soft edge is
                                    // wide in its texels (an R3D init hint); fewer cost less, edges grainier
    float shadowRange;              // m, 0 = the map's sun.range
    float shadowSoftness;           // 0 = the map's sun.softness
    R3D_SunShadowMode shadowMode;
    // Ambient occlusion / indirect light
    R3D_AoMode ao;
    float aoVolumeVoxel;            // m; with R3D_AO_BAKED 0 = 0.5. > 0 with another mode: the volume on top
    float aoVolumeIntensity;        // with R3D_AO_BAKED 0 = 0.6, else 0 = 1
    int ssaoSamples, ssilSamples;   // 0 = the map's
    float ssaoRadius, ssaoIntensity, ssilRadius;    // 0 = the map's
    // Fog
    bool volumetricFog;             // false turns the map's volumetric fog off
    float fogStepScale;             // x the map's march step (1 = the map's; 2 = half the steps)
    float fogLengthScale;           // x the map's march length (1 = the map's)
    float fogCacheVoxel;            // > 0: bake the fog's sun visibility (m), 0 = off
    int fogCacheSub;                // sub^3 samples per voxel (1..4)
    bool distanceFog;               // false turns the map's distance fog off
    // Post
    bool bloom;                     // false: bloom off, exposure x env bloom.offExposure (default 1.19)
    float bloomIntensityScale;      // x the map's bloom intensity
    int ssr, ssgi;                  // -1 off, 0 the map's, 1 on (with the map's parameters)
    bool probes;                    // false: no reflection probes (R3D_RenderSettings.probesOff)
    // Display trims on top of the map's grading (multipliers, 1 = the map's)
    float exposure, brightness, contrast, saturation;
    // Performance (same image)
    bool depthPrepass;
    // Detail
    float lodPixels;                // level of detail error in pixels (R3D_RenderSettings), 0 = off
    bool streaming;                 // level 0 streamed (R3D_RenderSettings)
    int streamBudgetMB;             //   and its cap, 0 = none
    bool textureStreaming;          // textures streamed from the map's pack (R3D_RenderSettings), false in every preset
    int textureBudgetMB;            //   and their cap, 0 = by the video memory
    int effectDetail;                 // 1..3 (R3D_RenderSettings.effectDetail), 0 = 3
    int fogBankSteps;               // steps of a view ray through the fog banks, 0 = 18 (R3D_RenderSettings)
} R3D_Quality;

#ifdef __cplusplus
extern "C" {
#endif

// Potato / low / medium / high / ultra (the scene exactly, but for the level of detail); R3D_QUALITY_CUSTOM returns ultra
R3DAPI R3D_Quality R3D_GetQualityPreset(R3D_QualityLevel level);

// The same names for a phone or a tablet: every preset but ultra also draws at a lower resolution and scales up
R3DAPI R3D_Quality R3D_GetQualityPresetMobile(R3D_QualityLevel level);

// "potato" .. "ultra", "custom"; a level outside the enum is a bug: an assert, NULL under NDEBUG
R3DAPI const char *R3D_GetQualityName(R3D_QualityLevel level);
R3DAPI bool R3D_GetQualityFromName(const char *name, R3D_QualityLevel *level);

// The preset q equals field by field, else R3D_QUALITY_CUSTOM
R3DAPI R3D_QualityLevel R3D_MatchQuality(const R3D_Quality *q);
R3DAPI bool R3D_IsQualityEqual(const R3D_Quality *a, const R3D_Quality *b);

// Puts q on top of R3D_GetEnvironment(), into which the scene's own values were just written (it scales them: twice
// would scale twice), sets the anti-aliasing mode and returns `rs` with q's settings. bloomOffExposure: the exposure's
// factor where q turns the scene's bloom off. gpu: false: R3D isn't initialized, only the settings are made.
// q's shadowSize, shadowCascades and shadowTaps are hints for before R3D_Init and not applied here
R3DAPI R3D_RenderSettings R3D_ApplyQuality(const R3D_Quality *q, R3D_RenderSettings rs, float bloomOffExposure, bool gpu);

// The settings with every value in its range
R3DAPI R3D_RenderSettings R3D_CheckRenderSettings(R3D_RenderSettings rs);

// R3D's internal resolution and upscale filter for an output of outW x outH pixels. Changes R3D only when it must
R3DAPI void R3D_ApplyRenderResolution(const R3D_RenderSettings *rs, int outW, int outH);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
