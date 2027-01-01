/* lit.frag -- Surfaces lit while they are drawn: the forward render path (docs/render_paths.md)
 *
 * Unlike forward.frag it reads the lamps from a grid in the world, casts one lamp shadow per
 * pixel and takes fewer taps: it is made for the GPUs of phones.
 *
 * R3D builds a program per set of features (r3d_shader_use_lit), so that none pays for a branch it
 * doesn't take:
 *   LIT_ALPHA        alpha test, blending, the fade over a band of distances
 *   LIT_SUN          the directional light
 *   LIT_LAMPS        the lamp grid
 *   LIT_LAMP_MORE    with it: a cell has more than 8 lamps, in a second texel
 *   LIT_LAMP_FADES   with it: a cell left a lamp out, which fades towards it
 *   LIT_SHADOW_SPOT  shadows of spot lights
 *   LIT_SHADOW_OMNI  shadows of point lights, with LIT_OMNI_0 .. LIT_OMNI_3 for the sizes of cube there are
 *   LIT_SKY_VIS      the baked sky visibility
 *   LIT_SKY_EDGES    with it: the volume has edge words, thin walls keep its light out
 *   FOG_BANKS        a blended surface among fog banks
 *
 * A package's code is part of this file from <user/scene.frag> on, its macros too (`V` or `F` for a
 * type, say). Everything of our own is therefore above it, and main() uses no short names.
 */

#version 330 core

// ================================
// Extensions
// ================================

#ifndef GL_ES   // (the ES prelude has the extensions)
#extension GL_ARB_texture_cube_map_array : enable
#endif

// ================================
// Includes
// ================================

#include <lib/cube_array.glsl>
#include <ubo/frame.glsl>
#include <ubo/view.glsl>
#include <ubo/env.glsl>
#include <lib/math.glsl>
#include <lib/pbr.glsl>
#include <lib/ibl.glsl>
#include <wrap/fog.glsl>
#if defined(FOG_BANKS)
#include <wrap/fogbank.glsl>
#endif

#if defined(LIT_SUN)
#include <ubo/light.glsl>
#undef light    // (its shorthand for uLight)
#endif

#if defined(LIT_SHADOW_SPOT) || defined(LIT_SHADOW_OMNI)
#define LIT_LAMP_SHADOWS
#endif

// ================================
// In - Varyings
// ================================

smooth in vec3 vPosition;
smooth in vec2 vTexCoord;
flat   in vec3 vEmission;
smooth in vec4 vColor;
smooth in mat3 vTBN;

// ================================
// Out - Fragments
// ================================

layout(location = 0) out vec4 FragColor;

// ================================
// Samplers & Uniforms
// ================================

uniform sampler2D uAlbedoMap;
uniform sampler2D uEmissionMap;
uniform sampler2D uNormalMap;
uniform sampler2D uOrmMap;

uniform CubeArray uIrradianceTex;

uniform float uAlphaCutoff;
uniform float uCutoffSign;
uniform float uNormalScale;
uniform float uOcclusion;
uniform float uRoughness;
uniform float uMetalness;
uniform float uSpecular;

#if defined(LIT_ALPHA)
uniform vec2 uFade;             //< The band of distances the draw fades over (see geometry.frag); y = 0: none
#endif

#if defined(LIT_SUN)
uniform sampler2DArrayShadow uShadowDirTex;
uniform float uSunNormalOffset; //< The shadow is looked up this far out along the normal (m)
#endif

#if defined(LIT_LAMPS)
#if defined(LIT_LAMP_MORE)
#define LIT_CELL_LAMPS 16               //< The most lamps a cell keeps, CELL_LAMPS in r3d_lampgrid.c
#else
#define LIT_CELL_LAMPS 8                //< TEXEL_LAMPS
#endif
#define LIT_NO_LAMP 0x7FFF
uniform highp usampler3D uLampCells;    //< Per cell its lamps, strongest first: numbers of 15 bits, 8 to a texel. The top bit of the 8th: more in a second texel, half the width further in x
#if defined(LIT_LAMP_FADES)
uniform highp usampler3D uLampCorners;  //< The same way per lamp 8 bits: the corners where the lamp is whole, 0 where a cell around leaves it out
#endif
uniform highp sampler2D uLampData;      //< 12 texels per lamp, see Lit_Lamp
uniform vec4 uLampGrid;                 //< The grid's corner in the world, 1 / cell size
#endif

#if defined(LIT_SHADOW_SPOT)
uniform sampler2DArrayShadow uShadowSpotTex;
#endif
#if defined(LIT_OMNI_0)
uniform CubeArrayShadow uShadowOmniTex;
#endif
#if defined(LIT_OMNI_1)
uniform CubeArrayShadow uShadowOmniTex1;
#endif
#if defined(LIT_OMNI_2)
uniform CubeArrayShadow uShadowOmniTex2;
#endif
#if defined(LIT_OMNI_3)
uniform CubeArrayShadow uShadowOmniTex3;
#endif

#if defined(LIT_SKY_VIS)
uniform highp sampler3D uSkyVisTex; //< r: visibility; g, b: the edge word (LIT_SKY_EDGES), see ambient.frag
uniform vec3 uSkyVisMin;
uniform vec3 uSkyVisInvExtent;
uniform vec3 uSkyVisParams;     //< offset along the normal (m), floor, 1 / full
#endif

// ================================
// Surface
// ================================

// One light on the surface, times the cosine, without the light's own colour
vec3 Lit_Brdf(vec3 kD, vec3 F0, float roughness, float specular, vec3 N, vec3 V, vec3 L, float NoV, float NoL)
{
    vec3 H = normalize(V + L);
    float LoH = max(dot(L, H), 0.0);
    float NoH = max(dot(N, H), 0.0);

    float r = max(roughness, 0.045);
    float alpha = r * r;
    float shine = PBR_D_GGX(NoH, alpha) * PBR_V_SmithGGXCorrelated(NoV, NoL, alpha) * specular;

    return (kD * PBR_Fd_Burley(roughness, NoV, NoL, LoH) + PBR_F_Schlick(F0, LoH) * shine) * NoL;
}

// ================================
// Sun
// ================================

#if defined(LIT_SUN)

// Four bilinear lookups on a turned square. R3D uploads one map also for a cascaded sun
float Lit_SunShadow(vec3 P, float NoL, float dist)
{
    if (uLight.shadowLayer < 0 || dist >= uLight.range) return 1.0;

    vec3 c = (uLight.viewProj * vec4(P, 1.0)).xyz * 0.5 + 0.5;
    float ref = c.z - (uLight.shadowDepthBias + uLight.shadowSlopeBias * (1.0 - NoL));
    float layer = float(uLight.shadowLayer);
    vec2 a = vec2(0.25, 0.65) * uLight.shadowSoftness;
    vec2 b = vec2(-a.y, a.x);

    float lit = texture(uShadowDirTex, vec4(c.xy + a, layer, ref))
              + texture(uShadowDirTex, vec4(c.xy - a, layer, ref))
              + texture(uShadowDirTex, vec4(c.xy + b, layer, ref))
              + texture(uShadowDirTex, vec4(c.xy - b, layer, ref));

    // The fades of L_ShadowDirFade (wrap/light.glsl): the map's outermost hundredth, the last quarter of the range
    vec3 border = min(c, 1.0 - c);
    float fade = smoothstep(0.0, 0.01, min(border.x, min(border.y, border.z)))
               * smoothstep(uLight.range, uLight.range * 0.75, dist);
    return mix(1.0, lit * 0.25, fade * uLight.shadowOpacity);
}

vec3 Lit_Sun(vec3 P, vec3 kD, vec3 F0, float roughness, vec3 N, vec3 V, float NoV, float dist)
{
    vec3 L = -uLight.direction;
    float NoL = dot(N, L);
    if (NoL <= 0.0 || any(lessThan(P, uLight.clipMin)) || any(greaterThan(P, uLight.clipMax))) return vec3(0.0);

    return Lit_Brdf(kD, F0, roughness, uLight.specular, N, V, L, NoV, NoL) * uLight.color
         * (uLight.energy * Lit_SunShadow(P + N * uSunNormalOffset, NoL, dist));
}

#endif // LIT_SUN

// ================================
// Lamps
// ================================

#if defined(LIT_LAMPS)

// Texel i of lamp k (r3d_lampgrid.c writes them, 64 lamps to a row):
//   0 position, 1 / range           1 colour x energy, falloff      2 direction, 1 for a spot light
//   3 1 / (inner - outer cutoff), outer cutoff, specular, fill      4 clip box min, shadow layer or -1
//   5 clip box max, cube size tier  6 softness, opacity, depth bias, slope bias
//   7 far plane                     8 .. 11 rows of a spot light's shadow matrix
vec4 Lit_Lamp(int k, int i)
{
    return texelFetch(uLampData, ivec2((k & 63) * 12 + i, k >> 6), 0);
}

#if defined(LIT_SHADOW_OMNI)
float Lit_OmniTaps(CubeArrayShadow tex, vec3 dir, vec3 a, vec3 b, float layer, float ref)
{
    return CubeArrayTextureShadow(tex, vec4(dir + a, layer), ref)
         + CubeArrayTextureShadow(tex, vec4(dir - a, layer), ref)
         + CubeArrayTextureShadow(tex, vec4(dir + b, layer), ref)
         + CubeArrayTextureShadow(tex, vec4(dir - b, layer), ref);
}
#endif

#if defined(LIT_LAMP_SHADOWS)
float Lit_LampShadow(int k, vec3 P, vec3 N)
{
    vec4 s = Lit_Lamp(k, 6);
    float layer = Lit_Lamp(k, 4).w;
    vec3 away = P - Lit_Lamp(k, 0).xyz;
    float dist = max(length(away), 1e-4);
    vec3 dir = away / dist;
    float bias = s.z + s.w * (1.0 - max(dot(N, -dir), 0.0));
    vec2 a = vec2(0.25, 0.65) * s.x;
    vec2 b = vec2(-a.y, a.x);
    float lit = 4.0;

    if (Lit_Lamp(k, 2).w > 0.5)
    {
    #if defined(LIT_SHADOW_SPOT)
        vec4 p = vec4(P, 1.0);
        vec4 c = vec4(dot(Lit_Lamp(k, 8), p), dot(Lit_Lamp(k, 9), p), dot(Lit_Lamp(k, 10), p), dot(Lit_Lamp(k, 11), p));
        vec3 uvz = c.xyz / c.w * 0.5 + 0.5;
        uvz.z -= bias;
        lit = texture(uShadowSpotTex, vec4(uvz.xy + a, layer, uvz.z))
            + texture(uShadowSpotTex, vec4(uvz.xy - a, layer, uvz.z))
            + texture(uShadowSpotTex, vec4(uvz.xy + b, layer, uvz.z))
            + texture(uShadowSpotTex, vec4(uvz.xy - b, layer, uvz.z));
    #endif
    }
    else
    {
    #if defined(LIT_SHADOW_OMNI)
        float ref = (dist - bias) / Lit_Lamp(k, 7).x;
        int tier = int(Lit_Lamp(k, 5).w + 0.5);
        mat3 basis = M_OrthonormalBasis(dir);
        vec3 da = basis * vec3(a, 0.0);
        vec3 db = basis * vec3(b, 0.0);
    #if defined(LIT_OMNI_0)
        if (tier == 0) lit = Lit_OmniTaps(uShadowOmniTex, dir, da, db, layer, ref);
    #endif
    #if defined(LIT_OMNI_1)
        if (tier == 1) lit = Lit_OmniTaps(uShadowOmniTex1, dir, da, db, layer, ref);
    #endif
    #if defined(LIT_OMNI_2)
        if (tier == 2) lit = Lit_OmniTaps(uShadowOmniTex2, dir, da, db, layer, ref);
    #endif
    #if defined(LIT_OMNI_3)
        if (tier == 3) lit = Lit_OmniTaps(uShadowOmniTex3, dir, da, db, layer, ref);
    #endif
    #endif
    }

    return mix(1.0, lit * 0.25, s.y);
}
#endif // LIT_LAMP_SHADOWS

vec3 Lit_Lamps(vec3 P, vec3 kD, vec3 F0, float roughness, vec3 N, vec3 V, float NoV)
{
    // Nothing beyond the grid: the lamps fade out over two cells, by the distance from the eye (the
    // grid itself moves in whole cells)
    ivec3 size = textureSize(uLampCells, 0) / ivec3(2, 1, 1);
    vec3 g = (P - uLampGrid.xyz) * uLampGrid.w;
    vec3 room = vec3(size / 2 - 1) - abs(P - uView.position) * uLampGrid.w;
    float inside = clamp(min(room.x, min(room.y, room.z)) * 0.5, 0.0, 1.0);
    if (inside <= 0.0) return vec3(0.0);

    ivec3 cell = clamp(ivec3(floor(g)), ivec3(0), size - 1);
    uvec4 ids = texelFetch(uLampCells, cell, 0);
    if (int(ids.x & 0x7FFFu) == LIT_NO_LAMP) return vec3(0.0);
#if defined(LIT_LAMP_MORE)
    bool more = ids.w >= 0x80000000u;
#endif

#if defined(LIT_LAMP_FADES)
    // Where a cell has more lamps than fit, one that it leaves out must be gone at its border: the lamp
    // fades between the corners of the cells next to it
    uvec2 corners = texelFetch(uLampCorners, cell, 0).rg;
    vec3 f = clamp(g - vec3(cell), 0.0, 1.0);
#endif

    vec3 sum = vec3(0.0);
#if defined(LIT_LAMP_SHADOWS)
    vec3 bestLight = vec3(0.0);     // what the shadow takes away, for the lamp where that is most
    float best = 0.0, second = 0.0;
    int bestLamp = -1;
#endif

    for (int i = 0; i < LIT_CELL_LAMPS; i++)
    {
        int k = int(ids.x & 0x7FFFu);
        if (k == LIT_NO_LAMP)
        {
        #if defined(LIT_LAMP_MORE)
            if (!more) break;
            more = false;       // (8 lamps shifted out: the second texel)
            cell.x += size.x;
            ids = texelFetch(uLampCells, cell, 0);
        #if defined(LIT_LAMP_FADES)
            corners = texelFetch(uLampCorners, cell, 0).rg;
        #endif
            k = int(ids.x & 0x7FFFu);
        #else
            break;
        #endif
        }
        ids = uvec4((ids.x >> 16) | (ids.y << 16), (ids.y >> 16) | (ids.z << 16), (ids.z >> 16) | (ids.w << 16), (ids.w >> 16) | 0x7FFF0000u);
    #if defined(LIT_LAMP_FADES)
        uint whole = corners.x & 0xFFu;
        corners = uvec2((corners.x >> 8) | (corners.y << 24), corners.y >> 8);
    #endif

        vec4 at = Lit_Lamp(k, 0);
        vec3 toLamp = at.xyz - P;
        float dist = length(toLamp);
        float reach = 1.0 - dist * at.w;
        if (reach <= 0.0) continue;

        vec4 clipMin = Lit_Lamp(k, 4);
        if (any(lessThan(P, clipMin.xyz)) || any(greaterThan(P, Lit_Lamp(k, 5).xyz))) continue;

        vec4 color = Lit_Lamp(k, 1);
        vec4 axis = Lit_Lamp(k, 2);
        vec4 cone = Lit_Lamp(k, 3);
        vec3 L = toLamp / max(dist, 1e-4);

        reach = pow(reach, color.w);
    #if defined(LIT_LAMP_FADES)
        if (whole != 0xFFu)
        {
            vec4 z0 = vec4((uvec4(whole) >> uvec4(0u, 1u, 2u, 3u)) & 1u);
            vec4 z1 = vec4((uvec4(whole) >> uvec4(4u, 5u, 6u, 7u)) & 1u);
            vec4 z = mix(z0, z1, f.z);
            vec2 y = mix(z.xy, z.zw, f.y);
            reach *= mix(y.x, y.y, f.x);
        }
    #endif
        if (axis.w > 0.5) reach *= smoothstep(0.0, 1.0, (dot(L, -axis.xyz) - cone.y) * cone.x);
        if (reach <= 0.0) continue;

        // `fill` also reaches what the lamp doesn't hit directly
        float NoL = max(dot(N, L), 0.0);
        vec3 fill = kD * cone.w;
        sum += color.rgb * fill * reach;
        if (NoL <= 0.0) continue;

        vec3 direct = color.rgb * (Lit_Brdf(kD, F0, roughness, cone.z, N, V, L, NoV, NoL) - fill * NoL) * reach;
        sum += direct;

    #if defined(LIT_LAMP_SHADOWS)
        if (clipMin.w >= 0.0)
        {
            float weight = dot(color.rgb, vec3(1.0)) * reach * NoL;
            if (weight > best) { second = best; best = weight; bestLamp = k; bestLight = direct; }
            else second = max(second, weight);
        }
    #endif
    }

#if defined(LIT_LAMP_SHADOWS)
    // One shadow per pixel. Where two lamps are about as strong both go without, or an edge would show there
    if (bestLamp >= 0)
    {
        float sure = clamp((best - second) / (0.15 * best), 0.0, 1.0);
        if (sure > 0.0) sum -= bestLight * ((1.0 - Lit_LampShadow(bestLamp, P, N)) * sure);
    }
#endif

    return sum * inside;
}

#endif // LIT_LAMPS

// ================================
// Ambient
// ================================

#if defined(LIT_SKY_VIS)

#if defined(LIT_SKY_EDGES)
// How much of an axis' low and high side is open to a point at f between them. q: where geometry cuts the
// 4 voxel edges along the axis (5 bits, 0: nowhere), w: how near the point is to each of them
vec2 Lit_SkyOpen(uvec4 q, vec4 w, float f)
{
    vec4 cut = vec4(greaterThan(q, uvec4(0u))) * w;
    vec4 before = vec4(lessThan(vec4(f), (vec4(q) - 0.5) / 31.0));   // the point is on the low side of the cut
    return 1.0 - clamp(vec2(dot(cut, 1.0 - before), dot(cut, before)), 0.0, 1.0);
}

// SkyVisRead of ambient.frag, the same value: a trilinear read without the voxels behind a wall. There
// each of the 8 voxels has its own weight; the weights are a product over the axes, so here each axis has two
float Lit_SkyRead(vec3 uvw)
{
    ivec3 top = textureSize(uSkyVisTex, 0) - 1;
    vec3 g = uvw * vec3(top + 1) - 0.5;
    vec3 f = fract(g);
    ivec3 i0 = ivec3(floor(g));
    ivec3 a = clamp(i0, ivec3(0), top), b = clamp(i0 + 1, ivec3(0), top);

    vec3 v0 = texelFetch(uSkyVisTex, a, 0).rgb;
    vec3 v1 = texelFetch(uSkyVisTex, ivec3(b.x, a.y, a.z), 0).rgb;
    vec3 v2 = texelFetch(uSkyVisTex, ivec3(a.x, b.y, a.z), 0).rgb;
    vec3 v3 = texelFetch(uSkyVisTex, ivec3(b.x, b.y, a.z), 0).rgb;
    vec3 v4 = texelFetch(uSkyVisTex, ivec3(a.x, a.y, b.z), 0).rgb;
    vec3 v5 = texelFetch(uSkyVisTex, ivec3(b.x, a.y, b.z), 0).rgb;
    vec3 v6 = texelFetch(uSkyVisTex, ivec3(a.x, b.y, b.z), 0).rgb;
    float v7 = texelFetch(uSkyVisTex, b, 0).r;

    // Voxels 0 .. 3 and 4 .. 6 (7 starts no edge): x in bits 0 .. 4, y in 5 .. 9, z in 10 .. 14
    uvec4 lo = uvec4(vec4(v0.g, v1.g, v2.g, v3.g) * 255.0 + 0.5) | (uvec4(vec4(v0.b, v1.b, v2.b, v3.b) * 255.0 + 0.5) << 8u);
    uvec4 hi = uvec4(vec4(v4.g, v5.g, v6.g, 0.0) * 255.0 + 0.5) | (uvec4(vec4(v4.b, v5.b, v6.b, 0.0) * 255.0 + 0.5) << 8u);

    vec2 x = vec2(1.0 - f.x, f.x), y = vec2(1.0 - f.y, f.y), z = vec2(1.0 - f.z, f.z);
    vec2 ox = x * Lit_SkyOpen(uvec4(lo.xz, hi.xz) & 31u, vec4(y * z.x, y * z.y), f.x);
    vec2 oy = y * Lit_SkyOpen((uvec4(lo.xy, hi.xy) >> 5u) & 31u, vec4(x * z.x, x * z.y), f.y);
    vec2 oz = z * Lit_SkyOpen((lo >> 10u) & 31u, vec4(x * y.x, x * y.y), f.z);

    vec4 low = vec4(v0.r, v1.r, v2.r, v3.r), high = vec4(v4.r, v5.r, v6.r, v7);
    float open = dot(low * oz.x + high * oz.y, vec4(ox * oy.x, ox * oy.y));
    float tri = dot(low * z.x + high * z.y, vec4(x * y.x, x * y.y));
    float sum = (ox.x + ox.y) * (oy.x + oy.y) * (oz.x + oz.y);
    return (open + 1e-3 * tri) / (sum + 1e-3);      // (between two close walls no voxel is left: trilinear)
}
#endif

// SkyVisibility of ambient.frag. A volume without edge words takes one filtered lookup
float Lit_SkyVisibility(vec3 P, vec3 N)
{
    vec3 uvw = (P + N * uSkyVisParams.x - uSkyVisMin) * uSkyVisInvExtent;
    vec3 edge = min(uvw, 1.0 - uvw);
    float inside = clamp(min(edge.x, min(edge.y, edge.z)) * 32.0, 0.0, 1.0);
#if defined(LIT_SKY_EDGES)
    if (inside <= 0.0) return 1.0;
    float v = Lit_SkyRead(uvw);
#else
    float v = textureLod(uSkyVisTex, uvw, 0.0).r;
#endif
    float sky = mix(uSkyVisParams.y, 1.0, clamp(v * uSkyVisParams.z, 0.0, 1.0));
    return mix(1.0, sky, inside);
}
#endif

// Karis' fit of the split-sum table ("Physically Based Shading on Mobile")
vec2 Lit_EnvBrdf(float NoV, float roughness)
{
    vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a + r.zw;
}

// The ambient map has no sharp reflections here: its irradiance stands in for them, so metal isn't black
vec3 Lit_Ambient(vec3 kD, vec3 F0, float roughness, float occlusion, vec3 N, float NoV)
{
    vec3 diff, spec;
    if (uAmbient.irradiance >= 0)
    {
        diff = IBL_SampleIrradiance(uIrradianceTex, uAmbient.irradiance, N, uAmbient.rotation);
        spec = diff;
    }
    else
    {
        diff = uAmbient.color.rgb;
        spec = vec3(0.0);
    }
    IBL_MultiScattering(diff, spec, kD, F0, Lit_EnvBrdf(NoV, roughness), NoV);
    return (diff + spec) * (occlusion * uAmbient.energy);
}

// ================================
// All of it
// ================================

// N: the final normal. orm.w: specular. Without emission and fog
vec3 Lit_Surface(vec3 N, vec3 albedo, vec4 orm, float dist)
{
    vec3 P = vPosition;
    vec3 V = (uView.position - P) / max(dist, 1e-4);
    float NoV = max(dot(N, V), 1e-4);
    vec3 F0 = PBR_F0(orm.z, orm.w, albedo);
    vec3 kD = albedo * (1.0 - orm.z);

    float occlusion = orm.x;
#if defined(LIT_SKY_VIS)
    occlusion *= Lit_SkyVisibility(P, N);
#endif

    vec3 color = Lit_Ambient(kD, F0, orm.y, occlusion, N, NoV);
#if defined(LIT_SUN)
    color += Lit_Sun(P, kD, F0, orm.y, N, V, NoV, dist);
#endif
#if defined(LIT_LAMPS)
    color += Lit_Lamps(P, kD, F0, orm.y, N, V, NoV);
#endif
    return color;
}

// The pattern a draw dissolves in (geometry.frag)
float Lit_FadePattern()
{
    return fract(52.9829189 * fract(dot(floor(gl_FragCoord.xy), vec2(0.06711056, 0.00583715))));
}

// Fog by distance from the eye, not view depth: view depth changes when the camera only turns
vec4 Lit_Output(vec3 color, float alpha, float dist)
{
    vec4 result = vec4(mix(color, uFog.color.rgb, FogFactor(dist)), alpha);
#if defined(FOG_BANKS)
    result = FogBankMix(result, gl_FragCoord.xy * uFrame.texelSize, dist);
#endif
    return result;
}

// ================================
// User Override
// ================================

#include <user/scene.frag>

// ================================
// Main Function
// ================================

void main()
{
    float litDist = distance(vPosition, uView.position);
    float litAlpha = 1.0;

#if defined(LIT_ALPHA)
    float litGone = uFade.y > 0.0 ? clamp((litDist - uFade.x) * uFade.y, 0.0, 1.0) : 0.0;
    if (uCutoffSign > 0.0 && Lit_FadePattern() < litGone) discard;     // (opaque: dissolves; blended: below)
#endif

    SceneFragment(vTexCoord, vTBN, uAlphaCutoff, uCutoffSign);

    vec3 litNormal = normalize(mat3(TANGENT, BITANGENT, NORMAL) * M_NormalScale(NORMAL_MAP * 2.0 - 1.0, uNormalScale));
    if (!gl_FrontFacing) litNormal = -litNormal;    // two-sided meshes

#if defined(LIT_ALPHA)
    if (uCutoffSign <= 0.0) litAlpha = ALPHA * (1.0 - litGone);
#endif

    vec3 litColor = EMISSION + Lit_Surface(litNormal, ALBEDO, vec4(OCCLUSION, ROUGHNESS, METALNESS, SPECULAR), litDist);
    FragColor = Lit_Output(litColor, litAlpha, litDist);
}
