/* r3d_texture_stream.h -- R3D Choice of Texture Levels
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Which levels of its textures a scene needs: from who uses them and where the camera is. No OpenGL, no scene types and
// no files: it only decides. The caller loads and drops what
// R3D_NextTextureStreamChange says.
//
// A texture's level 0 is the largest. `first` is the largest level it has in memory: it has first .. levels - 1.
#ifndef R3D_TEXTURE_STREAM_H
#define R3D_TEXTURE_STREAM_H

#include "./r3d_platform.h"
#include <stdbool.h>
#include "raylib.h"

#ifdef __cplusplus
extern "C" {
#endif

#define R3D_TEXTURE_STREAM_AHEAD       8.0f        // m: levels are loaded for a camera this much nearer than it is
#define R3D_TEXTURE_STREAM_SMALL       64          // px: levels of this size and smaller always stay
#define R3D_TEXTURE_STREAM_SLICE       2048        // users looked at per call

// One use of a texture: everything in these bounds draws it with at least `density` texels (of level 0) per metre.
// 0 or less: not known, or somewhere none at all: level 0 is wanted at any distance
typedef struct { BoundingBox bounds; float density; int texture; } R3D_TextureStreamUser;

typedef struct {
    int width, height, levels;
    int top;                        // the smallest picture it can start at: `first` is 0 .. top
    int first;                      // what it has (or is on its way: R3D_NextTextureStreamChange)
    int whole;                      // how many users need all of it at any time
    bool stuck;                     // couldn't be read: left as it is
    float level, distance;          // wanted: the level as a number (INFINITY: no user); from the user that wants it most
    bool ahead;
    float nextLevel, nextDistance;  // the same, of the round under way
    bool nextAhead;
} R3D_TextureStreamEntry;

typedef struct {
    Vector3 position, forward;
    float pixels;                   // per metre at 1 m, where a pixel covers the least (a corner of the picture)
    bool flat;                      // an orthographic picture: `pixels` at every distance
} R3D_TextureStreamCamera;

typedef struct { int texture, first; } R3D_TextureStreamChange;      // the texture is to start at `first`

typedef struct {
    R3D_TextureStreamEntry *textures;
    int textureCount, textureCap;
    R3D_TextureStreamUser *users;
    int userCount, userCap;
    int at;                         // the next user to look at
    int *order;                     // the textures, the most urgent first
    int orderCap;
    double held;                    // bytes of what the textures have
    double limit;                   // bytes (INFINITY: none)
    float bias;                     // added to every wanted level to keep the limit
    bool looked;                    // a round is complete: `level` is known
} R3D_TextureStream;

R3DAPI void R3D_FreeTextureStream(R3D_TextureStream *s);

// The largest level a texture can start at, 0 when it can only be whole: of R3D_TEXTURE_STREAM_SMALL and smaller, but only as far as
// every halving down to it is exact (else its levels wouldn't be those of the whole texture)
R3DAPI int R3D_GetTextureStreamTop(int width, int height, int levels);

// Adds a texture that has the levels from `first` on. Its index, -1 when out of memory
R3DAPI int R3D_AddTextureStreamEntry(R3D_TextureStream *s, int width, int height, int levels, int first);
R3DAPI bool R3D_AddTextureStreamUser(R3D_TextureStream *s, int texture, BoundingBox bounds, float density);
// by: 1 for a user more that needs all of it at any time, -1 for one less
R3DAPI void R3D_KeepTextureStreamWhole(R3D_TextureStream *s, int texture, int by);

// Looks at the next R3D_TEXTURE_STREAM_SLICE users (all: at every one of them, from the start). True when a round is complete: what is
// wanted is up to date
R3DAPI bool R3D_LookTextureStream(R3D_TextureStream *s, const R3D_TextureStreamCamera *camera, bool all);

// The next texture to load or drop levels of, which from now on counts as done; false: nothing to do. Loads come
// first, the most urgent one first, unless they need room. drops: false: only loads that need no room
R3DAPI bool R3D_NextTextureStreamChange(R3D_TextureStream *s, bool drops, R3D_TextureStreamChange *change);

// The change didn't happen: the texture has the levels from `first` on, and is left as it is
R3DAPI void R3D_FailTextureStreamChange(R3D_TextureStream *s, int texture, int first);

// How many textures miss a level they want
R3DAPI int R3D_GetTextureStreamPending(const R3D_TextureStream *s);

// The bytes of a texture that starts at `first`
R3DAPI double R3D_GetTextureStreamBytes(const R3D_TextureStreamEntry *t, int first);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
