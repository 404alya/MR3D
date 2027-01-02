/* r3d_texture_streamer.h -- R3D Texture Streamer
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Loads and drops the levels of BC7 textures so that they have only what something on screen can ask for
// (r3d_texture_stream.h decides, from the uses it is told here). A texture keeps its OpenGL name, so nothing that holds it
// notices. A settled picture equals one with everything loaded: a use counts with the least its texture can change per
// metre, and what can't be reckoned with (surface shaders, billboards, transparent texels under an alpha test) is kept
// whole.
//
// A worker thread has the caller read levels into mapped staging buffers; the GL thread uploads from them, a few MiB a
// frame.
#ifndef R3D_TEXTURE_STREAMER_H
#define R3D_TEXTURE_STREAMER_H

#include "./r3d_box_volumes.h"
#include "./r3d_material.h"
#include "./r3d_mesh_data.h"
#include "./r3d_texture_stream.h"

typedef struct R3D_TextureStreamer R3D_TextureStreamer;

typedef struct {
    // Reads the levels first .. smallest of a texture into `to`, in one piece, the smallest first. From any thread, several
    // at once. False when it can't be read: the texture then stays as it is
    bool (*read)(void *ctx, void *owner, int index, int first, unsigned char *to);
    // The GL thread: the texture now has the levels from `first` on, `bytes` were uploaded (ok false: it stays as it was)
    void (*loaded)(void *ctx, void *owner, int index, int first, size_t bytes, bool ok);
    void *ctx;
} R3D_TextureStreamerCalls;

typedef struct {
    Texture2D texture;
    int width, height, levels;      // of the whole texture
    int first;                      // the largest level it has now
    bool color;                     // sRGB
    bool solid;                     // every texel is opaque
    bool whole;                     // always all of it
    void *owner;                    // the caller's name for it: owner and index
    int index;
} R3D_StreamedTexture;

#ifdef __cplusplus
extern "C" {
#endif

// NULL when out of memory
R3DAPI R3D_TextureStreamer *R3D_LoadTextureStreamer(R3D_TextureStreamerCalls calls);
R3DAPI void R3D_UnloadTextureStreamer(R3D_TextureStreamer *streamer);

// Ends the worker and forgets the textures and their uses: before any of them, or what they are read from, goes
R3DAPI void R3D_ClearTextureStreamer(R3D_TextureStreamer *streamer);

// What it knows of its textures, by their place
R3DAPI const R3D_TextureStream *R3D_GetTextureStreamerState(const R3D_TextureStreamer *streamer);
R3DAPI void *R3D_GetStreamedTextureOwner(const R3D_TextureStreamer *streamer, int texture);

// First all textures, then their uses. Each false when out of memory
R3DAPI bool R3D_AddStreamedTexture(R3D_TextureStreamer *streamer, const R3D_StreamedTexture *texture);

// Always all of a texture (an id that isn't streamed: nothing happens), of a material's textures
R3DAPI void R3D_KeepStreamedTexture(R3D_TextureStreamer *streamer, unsigned int id);
R3DAPI void R3D_KeepStreamedMaterial(R3D_TextureStreamer *streamer, const R3D_Material *material);

// A material is drawn within these bounds, its texture coordinates changing by at least uvDensity per metre before its
// uvScale (0: not known)
R3DAPI bool R3D_UseStreamedMaterial(R3D_TextureStreamer *streamer, const R3D_Material *material, BoundingBox bounds, float uvDensity);

// The same for boxes drawn with a unit cube, those of about the same density together (apart: each on its own, for
// boxes far from each other)
R3DAPI bool R3D_UseStreamedBoxes(R3D_TextureStreamer *streamer, const R3D_Material *material, const R3D_BoxList *boxes, const int *which,
                                 int count, const R3D_MeshData *cube, bool apart);

// aspect: of the picture; width, height: the size it is drawn at
R3DAPI R3D_TextureStreamCamera R3D_GetTextureStreamCamera(Camera3D camera, float aspect, int width, int height);

// A frame's loads and uploads for this camera, within `limit` bytes. settle: for so many seconds all that is wanted, what
// misses most first, in this call (INFINITY: until nothing is left, 0: only a frame's share; what is left comes with the
// next calls). keep (with settle): drop nothing, and forget this camera (a picture from another place). How many textures
// still miss something
R3DAPI int R3D_UpdateTextureStreamer(R3D_TextureStreamer *streamer, const R3D_TextureStreamCamera *camera, double limit, double settle, bool keep);

// Every texture as large as it is wanted from nowhere: those that are kept whole get all their levels, now
R3DAPI void R3D_LoadStreamedTextures(R3D_TextureStreamer *streamer);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
