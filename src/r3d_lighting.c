/* r3d_lighting.c -- R3D Lighting Module.
 *
 * Copyright (c) 2025-2026 Le Juez Victor
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_lighting.h>
#include <r3d_config.h>
#include <raymath.h>
#include <stddef.h>
#include <math.h>
#include <rlgl.h>

#include "./modules/r3d_light.h"

// ========================================
// PUBLIC API
// ========================================

// ----------------------------------------
// Lights Config Functions
// ----------------------------------------

R3D_Light R3D_CreateDirLight(Vector3 dir, Color color, float energy)
{
    R3D_Light light = {0};

    light.position    = (Vector3) {0};
    light.direction   = Vector3Normalize(dir);
    light.color       = color;
    light.energy      = energy;
    light.specular    = 1.0f;
    light.range       = 50.0f;
    light.falloff     = 1.0f;
    light.innerCutOff = 0.0f;
    light.outerCutOff = 180.0f;
    light.fogEnergy   = 1.0f;
    light.type        = R3D_LIGHT_DIR;

    return light;
}

R3D_Light R3D_CreateSpotLight(Vector3 pos, Vector3 dir, float range, Color color, float energy)
{
    R3D_Light light = {0};

    light.position    = pos;
    light.direction   = Vector3Normalize(dir);
    light.color       = color;
    light.energy      = energy;
    light.specular    = 1.0f;
    light.range       = range;
    light.falloff     = 1.0f;
    light.innerCutOff = 22.5f;
    light.outerCutOff = 45.0f;
    light.fogEnergy   = 1.0f;
    light.type        = R3D_LIGHT_SPOT;

    return light;
}

R3D_Light R3D_CreateOmniLight(Vector3 pos, float range, Color color, float energy)
{
    R3D_Light light = {0};

    light.position    = pos;
    light.direction   = (Vector3) {0};
    light.color       = color;
    light.energy      = energy;
    light.specular    = 1.0f;
    light.range       = range;
    light.falloff     = 1.0f;
    light.innerCutOff = 0.0f;
    light.outerCutOff = 180.0f;
    light.fogEnergy   = 1.0f;
    light.type        = R3D_LIGHT_OMNI;

    return light;
}

// ----------------------------------------
// Shadow Config Functions
// ----------------------------------------

// The i-th tier to try for an omni map when the array of tier `first` is as large as it can be: the
// smaller sizes, then the larger ones, but none above SPILL_SIZE_MAX (341 cubes of 512 take 1 GB, of
// 2048 they would take 17). -1: there is no further one
#define SPILL_SIZE_MAX 512
static int spill_tier(int first, int i)
{
    int tier = (first + i < R3D_SHADOW_OMNI_TIERS) ? first + i : R3D_SHADOW_OMNI_TIERS - 1 - i;
    return (tier > first || (tier >= 0 && r3d_light_omni_tier_size(tier) <= SPILL_SIZE_MAX)) ? tier : -1;
}

R3D_ShadowMap R3D_LoadShadowMap(R3D_LightType type)
{
    return R3D_LoadShadowMapSized(type, 0);
}

// An omni map can use a smaller cube (size > 0: the tier nearest to it, see
// r3d_light_omni_tier_for_size); the handle keeps the tier in its high 16 bits
R3D_ShadowMap R3D_LoadShadowMapSized(R3D_LightType type, int size)
{
    R3D_ShadowMap shadowMap = {0};

    int tier = (type == R3D_LIGHT_OMNI && size > 0) ? r3d_light_omni_tier_for_size(size) : 0;
    int layer = r3d_light_acquire_shadow_layer(type, tier);
    for (int i = 1, first = tier, next; layer < 0 && type == R3D_LIGHT_OMNI && (next = spill_tier(first, i)) >= 0; i++)
    {
        tier = next;
        layer = r3d_light_acquire_shadow_layer(type, tier);
    }
    if (!r3d_light_shadow_layer_is_valid(type, tier, layer))
    {
        R3D_TRACELOG(LOG_WARNING, "Failed to load shadow map (type: %s)", r3d_light_type_name(type));
        return shadowMap;
    }

    shadowMap.handle   = ((uint32_t)tier << 16) | (uint32_t)(1 + layer);
    shadowMap.softness = 1.0f;
    shadowMap.opacity  = 1.0f;
    shadowMap.cullMask = R3D_LAYER_ALL;
    shadowMap.type     = type;

    switch (type)
    {
    case R3D_LIGHT_DIR:
        shadowMap.depthBias = 0.0001f;
        shadowMap.slopeBias = 0.0015f;
        break;

    case R3D_LIGHT_SPOT:
        shadowMap.depthBias = 0.0001f;
        shadowMap.slopeBias = 0.0003f;
        break;

    case R3D_LIGHT_OMNI:
        shadowMap.depthBias = 0.025f;
        shadowMap.slopeBias = 0.1f;
        break;

    default:
        break;
    }

    R3D_TRACELOG(LOG_INFO, "Shadow map loaded successfully (type: %s)", r3d_light_type_name(type));

    return shadowMap;
}

int R3D_GetShadowLayerSize(R3D_LightType type)
{
    return r3d_light_shadow_map_size(type);
}

bool R3D_ReserveShadowMaps(R3D_LightType type, int count)
{
    return r3d_light_reserve_shadow_layers(type, 0, count) >= count;
}

bool R3D_ReserveShadowMapsSized(R3D_LightType type, int size, int count)
{
    int tier = (type == R3D_LIGHT_OMNI && size > 0) ? r3d_light_omni_tier_for_size(size) : 0;
    int got = r3d_light_reserve_shadow_layers(type, tier, count);
    for (int i = 1, next; got < count && type == R3D_LIGHT_OMNI && (next = spill_tier(tier, i)) >= 0; i++)
    {
        got += r3d_light_reserve_shadow_layers(type, next, count - got);
    }
    return got >= count;
}

// What every shadowed omni light's cube may take together, and the texel size aimed at where that isn't enough for
// full-size cubes
#define OMNI_SHADOW_BUDGET ((size_t)512 << 20)
#define OMNI_SHADOW_TEXEL 0.02f     // m, at the farthest point a light reaches
#define OMNI_SHADOW_TIERS 4

static size_t omni_cube_bytes(int size) { return (size_t)6 * (size_t)size * (size_t)size * 2; }   // DEPTH16

static int omni_tier_size(int full, int want)     // (as r3d_light_omni_tier_for_size: the tier nearest to want)
{
    int tier = 0;
    while (tier + 1 < OMNI_SHADOW_TIERS && want > 0 && want * 4 <= (full >> tier) * 3) tier++;
    return full >> tier;
}

float R3D_GetLampReach(Vector3 position, float range, const BoundingBox* clip)
{
    if (!clip) return range;
    Vector3 p = position, lo = clip->min, hi = clip->max;
    float dx = fmaxf(fabsf(p.x - lo.x), fabsf(p.x - hi.x));
    float dy = fmaxf(fabsf(p.y - lo.y), fabsf(p.y - hi.y));
    float dz = fmaxf(fabsf(p.z - lo.z), fabsf(p.z - hi.z));
    return fminf(range, sqrtf(dx * dx + dy * dy + dz * dz));
}

bool R3D_FitOmniShadowSizes(const float* reach, int* sizes, int lightCount)
{
    int full = R3D_GetHint(R3D_HINT_SHADOW_OMNI_SIZE);
    int smallest = full >> (OMNI_SHADOW_TIERS - 1);
    size_t total = 0;
    int count = 0;
    for (int i = 0; i < lightCount; i++)
    {
        if (!sizes[i]) continue;
        sizes[i] = full;
        total += omni_cube_bytes(full);
        count++;
    }
    if (total <= OMNI_SHADOW_BUDGET) return true;

    total = 0;
    for (int i = 0; i < lightCount; i++)
    {
        if (!sizes[i]) continue;
        // A cube face spans 90 degrees: 2 * reach metres across at the distance reach
        float want = 2.0f * reach[i] / OMNI_SHADOW_TEXEL;
        // (a negative or NaN range converts to no int: 0, the full size like every want <= 0)
        sizes[i] = omni_tier_size(full, want >= (float)full ? full : want > 0.0f ? (int)want : 0);
        total += omni_cube_bytes(sizes[i]);
    }
    while (total > OMNI_SHADOW_BUDGET)          // halve the largest cube (the first of them)
    {
        int big = -1;
        for (int i = 0; i < lightCount; i++)
        {
            if (sizes[i] > smallest && (big < 0 || sizes[i] > sizes[big])) big = i;
        }
        if (big < 0) break;
        total -= omni_cube_bytes(sizes[big]) - omni_cube_bytes(sizes[big] / 2);
        sizes[big] /= 2;
    }
    if (total > OMNI_SHADOW_BUDGET)
    {
        R3D_TRACELOG(LOG_WARNING, "%d shadowed point lights need %d MiB of shadow cubes at the smallest size (%d px), over the %d MiB budget",
                     count, (int)(total >> 20), smallest, (int)(OMNI_SHADOW_BUDGET >> 20));
        return false;
    }
    R3D_TRACELOG(LOG_INFO, "%d shadowed point lights sized to fit %d MiB of shadow cubes (%d MiB)",
                 count, (int)(OMNI_SHADOW_BUDGET >> 20), (int)(total >> 20));
    return true;
}

void R3D_TrimShadowMaps(R3D_LightType type)
{
    r3d_light_trim_shadow_layers(type);
}

void R3D_UnloadShadowMap(R3D_ShadowMap shadowMap)
{
    r3d_light_release_shadow_layer(shadowMap.type, R3D_SHADOW_HANDLE_TIER(shadowMap.handle), R3D_SHADOW_HANDLE_LAYER(shadowMap.handle));

    R3D_TRACELOG(LOG_INFO, "Shadow map unloaded successfully (type: %s)", r3d_light_type_name(shadowMap.type));
}

bool R3D_IsShadowMapValid(R3D_ShadowMap shadowMap)
{
    return r3d_light_shadow_layer_is_valid(shadowMap.type, R3D_SHADOW_HANDLE_TIER(shadowMap.handle), R3D_SHADOW_HANDLE_LAYER(shadowMap.handle));
}

int R3D_GetShadowMapSize(R3D_ShadowMap shadowMap)
{
    if (!R3D_IsShadowMapValid(shadowMap)) return 0;
    if (shadowMap.type == R3D_LIGHT_OMNI) return r3d_light_omni_tier_size(R3D_SHADOW_HANDLE_TIER(shadowMap.handle));
    return r3d_light_shadow_map_size(shadowMap.type);
}

// ----------------------------------------
// Light Helper Functions
// ----------------------------------------

static void r3d_draw_light_dir_debug(const R3D_Light* light)
{
    // Arrow parameters
    const float ARROW_LENGTH  = 1.5f;
    const float ARROW_HEAD    = 0.3f;
    const float ARROW_SPREAD  = 0.5f;
    const int   GRID_HALF     = 1;     // [-1, 0, 1] -> 3x3 grid

    Vector3 dir = Vector3Normalize(light->direction);

    // Build orthonormal basis around direction
    Vector3 ref = (fabsf(dir.y) < 0.999f) ? (Vector3){0,1,0} : (Vector3){1,0,0};
    Vector3 right = Vector3Normalize(Vector3CrossProduct(dir, ref));
    Vector3 up = Vector3CrossProduct(right, dir);

    Vector3 origin = light->position;

    for (int i = -GRID_HALF; i <= GRID_HALF; i++)
    {
        for (int j = -GRID_HALF; j <= GRID_HALF; j++)
        {
            // Offset arrow origin on the plane perpendicular to direction
            Vector3 offset = Vector3Add(
                Vector3Scale(right, (float)i * ARROW_SPREAD),
                Vector3Scale(up, (float)j * ARROW_SPREAD)
            );
            Vector3 from = Vector3Add(origin, offset);
            Vector3 to = Vector3Add(from, Vector3Scale(dir, ARROW_LENGTH));

            // Arrow shaft
            DrawLine3D(from, to, light->color);

            // Arrow head; 4 lines forming a cross-cap
            Vector3 head_base = Vector3Add(from, Vector3Scale(dir, ARROW_LENGTH - ARROW_HEAD));
            DrawLine3D(head_base, Vector3Add(head_base, Vector3Scale(right, ARROW_HEAD * 0.5f)), light->color);
            DrawLine3D(head_base, Vector3Add(head_base, Vector3Scale(right, -ARROW_HEAD * 0.5f)), light->color);
            DrawLine3D(head_base, Vector3Add(head_base, Vector3Scale(up, ARROW_HEAD * 0.5f)), light->color);
            DrawLine3D(head_base, Vector3Add(head_base, Vector3Scale(up, -ARROW_HEAD * 0.5f)), light->color);
        }
    }
}

static void r3d_draw_light_spot_debug(const R3D_Light* light)
{
    const int SEGMENTS = 32;

    Vector3 pos = light->position;
    Vector3 dir = Vector3Normalize(light->direction);

    // Build orthonormal basis
    Vector3 ref = (fabsf(dir.y) < 0.999f) ? (Vector3) {0,1,0} : (Vector3) {1,0,0};
    Vector3 right = Vector3Normalize(Vector3CrossProduct(dir, ref));
    Vector3 up = Vector3CrossProduct(right, dir);

    float anglesDeg[2] = { light->innerCutOff, light->outerCutOff };

    for (int c = 0; c < 2; c++)
    {
        float thetaRad = anglesDeg[c] * DEG2RAD;
        float radius = light->range * tanf(thetaRad);
        Vector3 base = Vector3Add(pos, Vector3Scale(dir, light->range));

        // Ring
        rlBegin(RL_LINES);
        rlColor4ub(light->color.r, light->color.g, light->color.b, 255);
        const float step = (2.0f * PI) / SEGMENTS;
        for (int i = 0; i < SEGMENTS; i++)
        {
            float a1 = i * step, a2 = (i + 1) * step;
            Vector3 p1 = Vector3Add(base, Vector3Add(
                Vector3Scale(right, cosf(a1) * radius),
                Vector3Scale(up,    sinf(a1) * radius)));
            Vector3 p2 = Vector3Add(base, Vector3Add(
                Vector3Scale(right, cosf(a2) * radius),
                Vector3Scale(up,    sinf(a2) * radius)));
            rlVertex3f(p1.x, p1.y, p1.z);
            rlVertex3f(p2.x, p2.y, p2.z);
        }
        rlEnd();

        // 4 lines from apex to ring (cardinal points only)
        float ringAngles[4] = {0, PI * 0.5f, PI, PI * 1.5f};
        for (int i = 0; i < 4; i++)
        {
            Vector3 rim = Vector3Add(base, Vector3Add(
                Vector3Scale(right, cosf(ringAngles[i]) * radius),
                Vector3Scale(up,    sinf(ringAngles[i]) * radius)));
            DrawLine3D(pos, rim, light->color);
        }
    }

    // Small sphere at apex
    DrawSphereEx(pos, 0.05f, 4, 8, light->color);
}

static void r3d_draw_light_omni_debug(const R3D_Light* light)
{
    const int   SEGMENTS = 32;
    const float STEP     = (2.0f * PI) / SEGMENTS;

    Vector3 pos = light->position;
    float range = light->range;

    // 3 orthogonal circles (XY, XZ, YZ planes)
    rlBegin(RL_LINES);
    rlColor4ub(light->color.r, light->color.g, light->color.b, 255);
    for (int i = 0; i < SEGMENTS; i++)
    {
        float a1 = i * STEP, a2 = (i + 1) * STEP;
        float c1 = cosf(a1) * range, s1 = sinf(a1) * range;
        float c2 = cosf(a2) * range, s2 = sinf(a2) * range;

        // XY plane
        rlVertex3f(pos.x + c1, pos.y + s1, pos.z);
        rlVertex3f(pos.x + c2, pos.y + s2, pos.z);
        // XZ plane
        rlVertex3f(pos.x + c1, pos.y, pos.z + s1);
        rlVertex3f(pos.x + c2, pos.y, pos.z + s2);
        // YZ plane
        rlVertex3f(pos.x, pos.y + c1, pos.z + s1);
        rlVertex3f(pos.x, pos.y + c2, pos.z + s2);
    }
    rlEnd();

    // Small sphere at center
    DrawSphereEx(pos, 0.05f, 4, 8, light->color);
}

void R3D_DrawLightDebug(R3D_Light light)
{
    switch (light.type)
    {
    case R3D_LIGHT_DIR:
        r3d_draw_light_dir_debug(&light);
        break;
    case R3D_LIGHT_SPOT:
        r3d_draw_light_spot_debug(&light);
        break;
    case R3D_LIGHT_OMNI:
        r3d_draw_light_omni_debug(&light);
        break;
    default:
        break;
    }
}
