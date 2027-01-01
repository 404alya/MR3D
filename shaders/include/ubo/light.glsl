/* light.glsl -- Light data structures and uniform block.
 *
 * Copyright (c) 2025-2026 Le Juez Victor
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#define LIGHT_DIR   0
#define LIGHT_SPOT  1
#define LIGHT_OMNI  2

struct Light {      // (scene/forward.frag copies it member by member: a new one goes there too)
    mat4 viewProj;
    vec3 color;
    vec3 position;
    vec3 direction;
    float energy;
    float specular;
    float range;
    float falloff;
    float innerCutOff;
    float outerCutOff;
    float fogEnergy;
    float shadowSoftness;
    float shadowOpacity;
    float shadowDepthBias;
    float shadowSlopeBias;
    float shadowFar;
    int shadowLayer;        //< less than zero if no shadows
    int type;
    int shadowTier;         //< omni cube tier, 0 = full size
    int shadowCascades;     //< cascades of a sun, 0 or 1 = not cascaded
    float fill;             //< diffuse fill on what the light doesn't hit directly
    vec3 clipMin;           //< world-space clip box; +-1e30 without one
    vec3 clipMax;
    int cascadeFarLast;     //< not 0: the last cascade is the sun's far map, which may end before the cascade does
    mat4 cascadeViewProj[3]; //< cascade k (1..3) = [k-1]; cascade 0 is viewProj
    ivec4 cascadeLayer;      //< array layer of cascade k
    vec4 cascadeEnd;         //< cascade k is used up to this eye distance (m)
    vec4 cascadeDepthBias;
    vec4 cascadeSlopeBias;
    vec4 cascadeSoftness;    //< PCF radius of cascade k (uv units of the layer)
};

#ifdef MAX_LIGHTS_FORWARD
layout(std140) uniform LightArrayBlock {
    Light uLights[MAX_LIGHTS_FORWARD];
    int uNumLights;
};
#else
layout(std140) uniform LightBlock {
    Light uLight;
};
#endif

// A function that reads a light takes it as `LIGHT_PARAM` and is given it as `LIGHT_ARG` (both with their
// comma). With one light in the block there is none to pass: `light` is uLight. Qualcomm's compiler (Adreno
// 620) reads a whole struct out of a uniform block as if vec3 took 12 bytes, not 16: in a function given
// uLight itself, everything after the first vec3 was another member's.
#ifdef MAX_LIGHTS_FORWARD
#define LIGHT_PARAM Light light,
#define LIGHT_ARG light,
#else
#define LIGHT_PARAM
#define LIGHT_ARG
#define light uLight
#endif
