/* r3d_lighting.h -- R3D Lighting Module.
 *
 * Copyright (c) 2025-2026 Le Juez Victor
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#ifndef R3D_LIGHTING_H
#define R3D_LIGHTING_H

#include "./r3d_platform.h"
#include "./r3d_camera.h"
#include <raylib.h>
#include <stdint.h>

/**
 * @defgroup Lighting
 * @{
 */

// ========================================
// ENUMS TYPES
// ========================================

/**
 * @brief Types of lights supported by the rendering engine.
 *
 * Each light type has different behaviors and use cases.
 */
typedef enum R3D_LightType {
    R3D_LIGHT_DIR,                      ///< Directional light, affects the entire scene with parallel rays.
    R3D_LIGHT_SPOT,                     ///< Spot light, emits light in a cone shape.
    R3D_LIGHT_OMNI,                     ///< Omni light, emits light in all directions from a single point.
    R3D_LIGHT_TYPE_COUNT
} R3D_LightType;

// ========================================
// STRUCTS TYPES
// ========================================

/**
 * @brief Describes a light source.
 */
typedef struct R3D_Light {
    Vector3 position;       ///< Light position (spot/omni)
    Vector3 direction;      ///< Light direction (spot/dir)
    Color color;            ///< Light color
    float energy;           ///< Light intensity/brightness multiplier
    float specular;         ///< Specular reflection intensity multiplier
    float range;            ///< Maximum distance (spot/omni)
    float falloff;          ///< Distance falloff factor (spot/omni)
    float innerCutOff;      ///< Spot light inner cutoff angle (degrees)
    float outerCutOff;      ///< Spot light outer cutoff angle (degrees)
    float fogEnergy;        ///< Volumetric fog energy multiplier
    R3D_LightType type;     ///< Light type (directional/spot/omni)
    bool clip;              ///< Light only reaches points inside [clipMin, clipMax]
    Vector3 clipMin;        ///< World-space clip box minimum corner (when clip is true)
    Vector3 clipMax;        ///< World-space clip box maximum corner (when clip is true)
} R3D_Light;

/**
 * @brief Represents an allocated shadow map for a light.
 */
typedef struct R3D_ShadowMap {
    uint32_t handle;        ///< Internal shadow map handle (don't touch)
    float softness;         ///< Softness factor for penumbra
    float opacity;          ///< Shadow opacity factor
    float depthBias;        ///< Constant depth bias
    float slopeBias;        ///< Slope-scaled depth bias
    R3D_Layer cullMask;     ///< Layers considered when culling shadow casters for this map
    R3D_LightType type;     ///< Light type this shadow map was allocated for
} R3D_ShadowMap;

// ========================================
// PUBLIC API
// ========================================

#ifdef __cplusplus
extern "C" {
#endif

// ----------------------------------------
// LIGHTING: Lights Functions
// ----------------------------------------

/**
 * @brief Creates a directional light.
 */
R3DAPI R3D_Light R3D_CreateDirLight(Vector3 dir, Color color, float energy);

/**
 * @brief Creates a spot light, with default inner/outer cutoff angles of 22.5/45 degrees.
 */
R3DAPI R3D_Light R3D_CreateSpotLight(Vector3 pos, Vector3 dir, float range, Color color, float energy);

/**
 * @brief Creates an omnidirectional (point) light.
 */
R3DAPI R3D_Light R3D_CreateOmniLight(Vector3 pos, float range, Color color, float energy);

// ----------------------------------------
// LIGHTING: Shadow Functions
// ----------------------------------------

/**
 * @brief Allocates a shadow map layer for a given light type.
 *
 * The shadow map resolution is fixed per light type and configured via
 * R3D_HINT_SHADOW_DIR_SIZE, R3D_HINT_SHADOW_SPOT_SIZE and R3D_HINT_SHADOW_OMNI_SIZE
 * before R3D is initialized (a directional layer is smaller with R3D_HINT_SHADOW_DIR_CASCADES > 1,
 * see R3D_GetShadowMapSize()).
 *
 * @param type The light type this shadow map will be used with (must match
 *             the type of the light it is later passed to via R3D_PushLight()).
 */
R3DAPI R3D_ShadowMap R3D_LoadShadowMap(R3D_LightType type);

/**
 * @brief Allocates a shadow map layer of about `size` texels per side.
 *
 * Omni maps come in tiers: R3D_HINT_SHADOW_OMNI_SIZE and its 1/2, 1/4 and 1/8. The tier
 * nearest to `size` is used (clamped); size <= 0, and every other light type, gives the
 * hint's size, as R3D_LoadShadowMap() does. R3D_GetShadowMapSize() tells which one it got.
 */
R3DAPI R3D_ShadowMap R3D_LoadShadowMapSized(R3D_LightType type, int size);

/**
 * @brief The side in texels of the shadow map's layer (0 for an invalid map).
 */
R3DAPI int R3D_GetShadowMapSize(R3D_ShadowMap shadowMap);

/**
 * @brief The side in texels of a layer that R3D_LoadShadowMap(type) gives, known before any is loaded.
 */
R3DAPI int R3D_GetShadowLayerSize(R3D_LightType type);

/**
 * @brief Makes room for `count` more shadow maps of the type in one allocation.
 *
 * All maps of a type share one array texture. Without a reservation its first map takes several
 * layers (directional: two per cascade), and each later growth holds the old and the new array
 * at once. Reserve what a scene needs before its first R3D_LoadShadowMap(). Omni maps: the
 * full-size tier only (R3D_ReserveShadowMapsSized() for the others).
 */
R3DAPI bool R3D_ReserveShadowMaps(R3D_LightType type, int count);

/**
 * @brief R3D_ReserveShadowMaps() for the maps that R3D_LoadShadowMapSized(type, size) gives.
 *
 * Omni maps of one size share an array that grows by a single cube, copying all earlier ones:
 * without a reservation the time to load a scene's lights grows with the square of their number.
 * An array has room for GL_MAX_ARRAY_TEXTURE_LAYERS / 6 cubes (341 where that is 2048), and for at most
 * half of the video memory where the driver tells it. Maps past it take a smaller size, or a
 * larger one up to 512, here and in R3D_LoadShadowMapSized(); when those are full too there is no map.
 */
R3DAPI bool R3D_ReserveShadowMapsSized(R3D_LightType type, int size, int count);

/**
 * @brief The farthest distance a lamp lights: its range, or its clip box's farthest corner when that is nearer (NULL: none).
 */
R3DAPI float R3D_GetLampReach(Vector3 position, float range, const BoundingBox* clip);

/**
 * @brief Cube sizes for all shadowed omni lights of a scene, for R3D_LoadShadowMapSized().
 *
 * While every light's full-size cube fits in 512 MiB, each gets the full size. Past it, each gets the size that gives
 * 2 cm per texel at the farthest point it lights (`reach`, R3D_GetLampReach()), and while that is still too much the
 * largest cubes are halved, down to the smallest size.
 *
 * @param sizes In: non-zero where the light has a shadow. Out: its cube's side in texels; 0 stays 0.
 * @return False when even the smallest cubes need more than that (logged).
 */
R3DAPI bool R3D_FitOmniShadowSizes(const float* reach, int* sizes, int lightCount);

/**
 * @brief Frees the video memory of the type's shadow maps when none is loaded any more.
 *
 * R3D_UnloadShadowMap() keeps the layers for reuse. Does nothing while a map of the type is loaded.
 * Call it before the frame's lights of that type are pushed.
 */
R3DAPI void R3D_TrimShadowMaps(R3D_LightType type);

/**
 * @brief Releases a shadow map, freeing its layer for reuse.
 */
R3DAPI void R3D_UnloadShadowMap(R3D_ShadowMap shadowMap);

/**
 * @brief Returns whether the shadow map has a valid allocated layer.
 */
R3DAPI bool R3D_IsShadowMapValid(R3D_ShadowMap shadowMap);

// ----------------------------------------
// LIGHTING: Light Helper Functions
// ----------------------------------------

/**
 * @brief Draws the area of influence of the light in 3D space.
 *
 * This function visualizes the area affected by a light in 3D space.
 * It draws the light's influence, such as the cone for spotlights or the volume for omni-lights.
 * This function is only relevant for spotlights and omni-lights.
 * 
 * @note This function should be called while using the default 3D rendering mode of raylib, 
 *       not with r3d's rendering mode. It uses raylib's 3D drawing functions to render the light's shape.
 *
 * @param light The light to visualize (see R3D_Light).
 */
R3DAPI void R3D_DrawLightDebug(R3D_Light light);

/**
 * @brief Gives every clipped spot and omni light a dim diffuse fill.
 *
 * Direct light alone leaves a face turned away from its lamp,
 * or one in the lamp's shadow, black. With a fill such a surface gets albedo x light colour x energy x
 * the light's distance (and cone) falloff x strength, fading to nothing where the light strikes head on;
 * only inside the light's clip box and range, and without specular. A light without a clip box gets none
 * (nothing would stop its fill at a wall), and neither does a directional light. 0 (the default) lights
 * as R3D does. Applies to the lights pushed after the call, kept until the next call.
 */
R3DAPI void R3D_SetLightFill(float strength);

#ifdef __cplusplus
} // extern "C"
#endif

/** @} */ // end of Lighting

#endif // R3D_LIGHTING_H
