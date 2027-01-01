/* r3d_quality.c -- R3D Quality Presets and Render Settings
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_quality.h>
#include <r3d/r3d_environment.h>
#include <raymath.h>
#include <assert.h>
#include <math.h>
#include <string.h>

// --- Graphics quality (R3D_Quality)
// Presets from the measured trade-off knobs (monolith's measurements.md, "Trade-off knobs"): ultra is the map exactly (but for the mesh levels and the
// sun's far shadow map past its range (R3D patch 50), on in every preset); high trades SSAO + SSIL for the baked
// occlusion volume and bakes the fog's sun visibility; medium also halves the fog march steps
// with a 4096 shadow map; low has no AO (SSAO turned back on takes 8 samples), bloom or SSR
// and a 2048 shadow map; potato is low without volumetric fog and reflection probes, with one 1024 shadow map
// and coarser far geometry. The sun's
// cascades and wide-edge taps scale too (R3D patch 44, measured 2026-12-13): ultra the map's
// cascades and 16 taps (R3D patch 47), high 3 cascades and 16 taps, medium 2 and 16, low 2 and 8 (one map would bring back
// the penumbra stripes near the camera for ~3 % of low's GPU time: the developer's choice). Every preset
// renders at full resolution: the render scale is never a preset's trade (the developer's
// choice, 2026-11-15), only a manual setting.

R3D_Quality R3D_GetQualityPreset(R3D_QualityLevel level)
{
    R3D_Quality q = {
        .renderScale = 1.0f, .upscale = R3D_UPSCALE_BICUBIC, .antiAliasing = R3D_ANTI_ALIASING_MODE_FXAA,
        .sunShadow = true, .sunShadowFar = true, .shadowTaps = 16, .shadowMode = R3D_SUN_SHADOW_TILES,     // 16: R3D patch 47
        .ao = R3D_AO_FULL,
        .volumetricFog = true, .fogStepScale = 1.0f, .fogLengthScale = 1.0f, .fogCacheSub = 2, .distanceFog = true,
        .bloom = true, .bloomIntensityScale = 1.0f,
        .exposure = 1.0f, .brightness = 1.0f, .contrast = 1.0f, .saturation = 1.0f,
        .depthPrepass = true,
        .lodPixels = 1.0f,          // (ultra too: under a pixel nothing visible is lost)
        .streaming = true,
        .effectDetail = 3,
        .fogBankSteps = 18,
        .probes = true,
    };
    switch (level) {
    case R3D_QUALITY_POTATO:
        q = R3D_GetQualityPreset(R3D_QUALITY_LOW);
        q.volumetricFog = false;    // the most expensive pass of low
        q.probes = false;
        q.lodPixels = 4.0f;
        q.shadowSize = 1024;
        q.shadowCascades = 1;
        q.sunShadowFar = false;
        q.fogBankSteps = 6;
        break;
    case R3D_QUALITY_LOW:
        q.lodPixels = 2.0f;
        q.ao = R3D_AO_OFF;
        q.ssaoSamples = 8;          // only when SSAO is turned back on: half the taps of full-res SSAO (patch 48)
        q.bloom = false;
        q.ssr = -1;                 // off even where the map has it (~-14% on an integrated GPU)
        q.shadowSize = 2048;
        q.shadowCascades = 2;       // 8 taps: not one map (its penumbra stripes near the camera)
        q.shadowTaps = 8;
        q.fogCacheVoxel = 0.5f;
        q.fogStepScale = 2.0f;
        q.effectDetail = 1;
        q.fogBankSteps = 8;
        break;
    case R3D_QUALITY_MEDIUM:
        q.lodPixels = 1.5f;
        q.ao = R3D_AO_BAKED;
        q.aoVolumeVoxel = 0.5f;
        q.aoVolumeIntensity = 0.6f;
        q.shadowSize = 4096;
        q.shadowCascades = 2;
        q.shadowTaps = 16;
        q.fogCacheVoxel = 0.5f;
        q.fogStepScale = 2.0f;
        q.effectDetail = 2;
        q.fogBankSteps = 10;
        break;
    case R3D_QUALITY_HIGH:
        q.ao = R3D_AO_BAKED;
        q.aoVolumeVoxel = 0.5f;
        q.aoVolumeIntensity = 0.6f;
        q.shadowCascades = 3;
        q.shadowTaps = 16;
        q.fogCacheVoxel = 0.5f;
        q.fogBankSteps = 14;
        break;
    default: break;     // ultra, custom
    }
    return q;
}

// Phones: the computer's presets one or two steps further down, plus the render scale, which helps most there: a
// frame's time follows the pixels it fills (a Mali-G52 at 2400 x 1080: 121 ms at potato, 47 ms at half the size;
// measured 2026-12-30)
R3D_Quality R3D_GetQualityPresetMobile(R3D_QualityLevel level)
{
    static const struct { R3D_QualityLevel base; float renderScale; } STEPS[] = {
        [R3D_QUALITY_POTATO] = { R3D_QUALITY_POTATO, 0.4f },
        [R3D_QUALITY_LOW]    = { R3D_QUALITY_POTATO, 0.5f },
        [R3D_QUALITY_MEDIUM] = { R3D_QUALITY_LOW,    0.5f },     // (the volumetric fog, reflection probes)
        [R3D_QUALITY_HIGH]   = { R3D_QUALITY_MEDIUM, 0.67f },
        [R3D_QUALITY_ULTRA]  = { R3D_QUALITY_HIGH,   1.0f },
        [R3D_QUALITY_CUSTOM] = { R3D_QUALITY_HIGH,   1.0f },
    };
    assert(level >= R3D_QUALITY_POTATO && level <= R3D_QUALITY_CUSTOM);
    R3D_Quality q = R3D_GetQualityPreset(STEPS[level].base);
    q.renderScale = STEPS[level].renderScale;
    // (bicubic would take a fifth of the two lowest presets' frame, for a difference hard to see on a small screen)
    if (level <= R3D_QUALITY_MEDIUM) q.upscale = R3D_UPSCALE_LINEAR;
    if (level < R3D_QUALITY_ULTRA) q.ssr = -1;      // (a third of medium's frame)
    return q;
}

// One name per R3D_QualityLevel, in enum order: a level added without a name fails the assert
static const char *const QUALITY_NAMES[] = { "potato", "low", "medium", "high", "ultra", "custom" };
_Static_assert(sizeof(QUALITY_NAMES) / sizeof(QUALITY_NAMES[0]) == R3D_QUALITY_CUSTOM + 1,
               "QUALITY_NAMES must name every R3D_QualityLevel");

// A level outside the enum is the caller's bug: it stops at the assert, and returns NULL where
// asserts are compiled out (NDEBUG), never another level's name
const char *R3D_GetQualityName(R3D_QualityLevel level)
{
    assert((int)level >= R3D_QUALITY_POTATO && level <= R3D_QUALITY_CUSTOM);
    if ((int)level < R3D_QUALITY_POTATO || level > R3D_QUALITY_CUSTOM) return NULL;
    return QUALITY_NAMES[level];
}

bool R3D_GetQualityFromName(const char *name, R3D_QualityLevel *level)
{
    for (int i = R3D_QUALITY_POTATO; i <= R3D_QUALITY_CUSTOM; i++)
        if (strcmp(name, QUALITY_NAMES[i]) == 0) { *level = (R3D_QualityLevel)i; return true; }
    return false;
}

bool R3D_IsQualityEqual(const R3D_Quality *a, const R3D_Quality *b)
{
#define EQ(f) (a->f == b->f)
    return EQ(renderScale) && EQ(upscale) && EQ(antiAliasing) && EQ(sunShadow) && EQ(sunShadowFar) && EQ(sunShadowCompact) && EQ(shadowSize) &&
           EQ(shadowCascades) && EQ(shadowTaps) &&
           EQ(shadowRange) && EQ(shadowSoftness) && EQ(shadowMode) && EQ(ao) && EQ(aoVolumeVoxel) &&
           EQ(aoVolumeIntensity) && EQ(ssaoSamples) && EQ(ssilSamples) && EQ(ssaoRadius) && EQ(ssaoIntensity) &&
           EQ(ssilRadius) && EQ(volumetricFog) && EQ(fogStepScale) && EQ(fogLengthScale) && EQ(fogCacheVoxel) &&
           EQ(fogCacheSub) && EQ(distanceFog) && EQ(bloom) && EQ(bloomIntensityScale) && EQ(ssr) && EQ(ssgi) &&
           EQ(exposure) && EQ(brightness) && EQ(contrast) && EQ(saturation) && EQ(depthPrepass) && EQ(lodPixels) &&
           EQ(streaming) && EQ(streamBudgetMB) && EQ(textureStreaming) && EQ(textureBudgetMB) && EQ(effectDetail) && EQ(fogBankSteps) && EQ(probes);
#undef EQ
}

R3D_QualityLevel R3D_MatchQuality(const R3D_Quality *q)
{
    for (int i = R3D_QUALITY_POTATO; i < R3D_QUALITY_CUSTOM; i++) {
        R3D_Quality p = R3D_GetQualityPreset((R3D_QualityLevel)i);
        if (R3D_IsQualityEqual(q, &p)) return (R3D_QualityLevel)i;
    }
    return R3D_QUALITY_CUSTOM;
}

// A non-finite float in R3D_Quality (a NaN from a bad settings file or an app bug) would
// pass every clamp and black out the frame: such a field takes ultra's value (the map's
// own) instead, with a warning. Returns how many fields it replaced.
static int QualitySanitize(R3D_Quality *q)
{
    const R3D_Quality ultra = R3D_GetQualityPreset(R3D_QUALITY_ULTRA);
    struct { const char *name; float *f; float def; } fields[] = {
        { "renderScale", &q->renderScale, ultra.renderScale },
        { "shadowRange", &q->shadowRange, ultra.shadowRange },
        { "shadowSoftness", &q->shadowSoftness, ultra.shadowSoftness },
        { "aoVolumeVoxel", &q->aoVolumeVoxel, ultra.aoVolumeVoxel },
        { "aoVolumeIntensity", &q->aoVolumeIntensity, ultra.aoVolumeIntensity },
        { "ssaoRadius", &q->ssaoRadius, ultra.ssaoRadius },
        { "ssaoIntensity", &q->ssaoIntensity, ultra.ssaoIntensity },
        { "ssilRadius", &q->ssilRadius, ultra.ssilRadius },
        { "fogStepScale", &q->fogStepScale, ultra.fogStepScale },
        { "fogLengthScale", &q->fogLengthScale, ultra.fogLengthScale },
        { "fogCacheVoxel", &q->fogCacheVoxel, ultra.fogCacheVoxel },
        { "bloomIntensityScale", &q->bloomIntensityScale, ultra.bloomIntensityScale },
        { "exposure", &q->exposure, ultra.exposure },
        { "brightness", &q->brightness, ultra.brightness },
        { "contrast", &q->contrast, ultra.contrast },
        { "saturation", &q->saturation, ultra.saturation },
        { "lodPixels", &q->lodPixels, ultra.lodPixels },
    };
    int n = 0;
    for (int i = 0; i < (int)(sizeof(fields) / sizeof(fields[0])); i++) {
        if (isfinite(*fields[i].f)) continue;
        TraceLog(LOG_WARNING, "R3D: quality %s is not a finite number, using %g", fields[i].name, fields[i].def);
        *fields[i].f = fields[i].def;
        n++;
    }
    return n;
}

R3D_RenderSettings R3D_ApplyQuality(const R3D_Quality *qIn, R3D_RenderSettings rs, float bloomOffExposure, bool gpu)
{
    R3D_Quality qs = *qIn;
    QualitySanitize(&qs);
    const R3D_Quality *q = &qs;
    rs.renderScale = q->renderScale;
    rs.upscale = q->upscale;
    rs.sunShadow = q->sunShadow;
    rs.sunShadowFar = q->sunShadowFar;
    rs.sunShadowCompact = q->sunShadowCompact;
    rs.shadowRange = q->shadowRange;
    rs.shadowSoftness = q->shadowSoftness;
    rs.shadowMode = q->shadowMode;
    rs.fogCacheVoxel = q->fogCacheVoxel;
    rs.fogCacheSub = q->fogCacheSub;
    rs.depthPrepass = q->depthPrepass;
    rs.lodPixels = q->lodPixels;
    rs.streaming = q->streaming;
    rs.streamBudgetMB = q->streamBudgetMB;
    rs.textureStreaming = q->textureStreaming;
    rs.textureBudgetMB = q->textureBudgetMB;
    rs.effectDetail = q->effectDetail;
    rs.fogBankSteps = q->fogBankSteps;
    rs.probesOff = !q->probes;
    if (q->ao == R3D_AO_BAKED) {
        // 0.6 matched the mean brightness of full SSAO + SSIL in views 1-3 within 1.3/255
        rs.aoVolumeVoxel = q->aoVolumeVoxel > 0.0f ? q->aoVolumeVoxel : 0.5f;
        rs.aoVolumeIntensity = q->aoVolumeIntensity > 0.0f ? q->aoVolumeIntensity : 0.6f;
    } else {
        rs.aoVolumeVoxel = q->aoVolumeVoxel;
        rs.aoVolumeIntensity = q->aoVolumeIntensity > 0.0f ? q->aoVolumeIntensity : 1.0f;
    }
    if (!gpu) return rs;
    if (R3D_GetAntiAliasingMode() != q->antiAliasing) R3D_SetAntiAliasingMode(q->antiAliasing);

    // The environment: relative to the map's, which the caller just wrote
    R3D_Environment *env = R3D_GetEnvironment();
    switch (q->ao) {
    case R3D_AO_SSAO: env->ssil.enabled = false; break;
    case R3D_AO_LITE: env->ssil.enabled = false; env->ssao.sampleCount = 8; break;
    case R3D_AO_BAKED:
    case R3D_AO_OFF: env->ssil.enabled = false; env->ssao.enabled = false; break;
    default: break;
    }
    if (q->ssaoSamples > 0) env->ssao.sampleCount = q->ssaoSamples;
    if (q->ssaoRadius > 0.0f) env->ssao.radius = q->ssaoRadius;
    if (q->ssaoIntensity > 0.0f) env->ssao.intensity = q->ssaoIntensity;
    if (q->ssilSamples > 0) env->ssil.sampleCount = q->ssilSamples;
    if (q->ssilRadius > 0.0f) env->ssil.radius = q->ssilRadius;
    if (!q->volumetricFog) env->volumetricFog.enabled = false;
    if (q->fogStepScale > 0.0f && q->fogStepScale != 1.0f) env->volumetricFog.stepSize *= q->fogStepScale;
    if (q->fogLengthScale > 0.0f && q->fogLengthScale != 1.0f) env->volumetricFog.length *= q->fogLengthScale;
    if (!q->distanceFog) env->fog.mode = R3D_FOG_DISABLED;
    // Without bloom the map's bloomOffExposure keeps the mean brightness (bloom with
    // threshold 0 is mostly a uniform lift; default 1.19, matched on the monolith map)
    if (!q->bloom && env->bloom.mode != R3D_BLOOM_DISABLED) {
        env->bloom.mode = R3D_BLOOM_DISABLED;
        env->tonemap.exposure *= bloomOffExposure;
    }
    if (q->bloomIntensityScale != 1.0f) env->bloom.intensity *= q->bloomIntensityScale;
    if (q->ssr) env->ssr.enabled = q->ssr > 0;
    if (q->ssgi) env->ssgi.enabled = q->ssgi > 0;
    if (q->exposure != 1.0f) env->tonemap.exposure *= q->exposure;
    if (q->brightness != 1.0f) env->color.brightness *= q->brightness;
    if (q->contrast != 1.0f) env->color.contrast *= q->contrast;
    if (q->saturation != 1.0f) env->color.saturation *= q->saturation;
    return rs;
}

// The settings with every value in its range (a NaN: the default)
R3D_RenderSettings R3D_CheckRenderSettings(R3D_RenderSettings rs)
{
    if (rs.fogCacheVoxel > 0.0f) {
        rs.fogCacheVoxel = Clamp(rs.fogCacheVoxel, 0.25f, 8.0f);
        rs.fogCacheSub = (int)Clamp((float)rs.fogCacheSub, 1.0f, 4.0f);
    } else rs.fogCacheVoxel = 0.0f;
    rs.renderScale = (rs.renderScale > 0.0f) ? Clamp(rs.renderScale, 0.25f, 1.0f) : 1.0f;
    rs.aoVolumeVoxel = rs.aoVolumeVoxel > 0.0f ? Clamp(rs.aoVolumeVoxel, 0.25f, 4.0f) : 0.0f;
    if (!(rs.aoVolumeIntensity >= 0.0f)) rs.aoVolumeIntensity = 1.0f;
    rs.shadowRange = rs.shadowRange > 0.0f ? Clamp(rs.shadowRange, 10.0f, 2000.0f) : 0.0f;
    rs.shadowSoftness = rs.shadowSoftness > 0.0f ? rs.shadowSoftness : 0.0f;
    rs.lodPixels = rs.lodPixels > 0.0f ? Clamp(rs.lodPixels, 0.1f, 100.0f) : 0.0f;   // (NaN: off)
    if (rs.streamBudgetMB < 0) rs.streamBudgetMB = 0;
    if (rs.textureBudgetMB < 0) rs.textureBudgetMB = 0;
    if (rs.effectDetail < 1 || rs.effectDetail > 3) rs.effectDetail = 3;
    rs.fogBankSteps = rs.fogBankSteps > 0 ? (int)Clamp((float)rs.fogBankSteps, 4.0f, 128.0f) : 18;
    if ((int)rs.upscale < (int)R3D_UPSCALE_NEAREST || (int)rs.upscale > (int)R3D_UPSCALE_LANCZOS) rs.upscale = R3D_UPSCALE_BICUBIC;
    return rs;
}

void R3D_ApplyRenderResolution(const R3D_RenderSettings *rs, int outW, int outH)
{
    // Rounded to the nearest pixel; renderScale 1 gives exactly the output size
    int w = (int)((float)outW * rs->renderScale + 0.5f), h = (int)((float)outH * rs->renderScale + 0.5f);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    int cw = 0, ch = 0;
    R3D_GetResolution(&cw, &ch);
    if (cw != w || ch != h) R3D_SetResolution(w, h);
    if (R3D_GetUpscaleMode() != rs->upscale) R3D_SetUpscaleMode(rs->upscale);
}
