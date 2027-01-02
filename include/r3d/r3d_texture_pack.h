/* r3d_texture_pack.h -- R3D Texture Pack
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// A file with a scene's textures as the graphics card takes them (BC7, every mip level) and other prepared data, so that
// a load only reads and uploads them. This part knows the format, reads it, checked, and writes it. Plain C11 on libc and
// the system's file calls (no raylib, no OpenGL), no global state. R3D_LoadTextureFromPack (r3d_texture.h) makes a texture
// of an entry, r3d_prepared_mesh.h the data of a model's simplified meshes.
// Reference: docs/texture_pack.md
#ifndef R3D_TEXTURE_PACK_H
#define R3D_TEXTURE_PACK_H

#include "./r3d_platform.h"
#include <stdbool.h>
#include <stddef.h>

#define R3D_TEXTURE_PACK_VERSION      2           // (version 1, without data entries and source stamps, is read too)
#define R3D_TEXTURE_PACK_LEVELS_MAX   16          // of a texture of 32768 px, the largest side

// One texture. Level 0 is the largest; the file holds a texture's levels in one piece, the smallest first
typedef struct {
    const char *key;                // what it is: the caller's name for it, such as its image's path
    bool isColor;                   // sRGB. One key can be in the pack twice, as colour and as data
    bool solid;                     // every texel is opaque (false also where that isn't known)
    int width, height, levels;
    int format;                     // the pixel format of the image it was made from (the caller's number)
    unsigned long long sourceSize, sourceHash;  // of the files it was made from
    unsigned long long sourceStamp;             // what the file system said of them then (the caller's number), 0: not known
    unsigned long long offset[R3D_TEXTURE_PACK_LEVELS_MAX];   // per level: where it is in the file
    size_t dataSize;                // > 0: no texture but this many bytes at offset[0], and width, height and levels are 0
} R3D_TexturePackEntry;

// An open pack; { 0 }: none
typedef struct {
    R3D_TexturePackEntry *entries;              // in the order they were written
    int count;
    unsigned long long size;        // of the file
    int *order;                     // the entries by key
    char *index;                    // the keys' memory
    void *file;
} R3D_TexturePack;

#ifdef __cplusplus
extern "C" {
#endif

// Opens a pack and checks all of its index. NULL when it is open, else what is wrong with it (a constant text; *pack is
// then { 0 }). The file stays open until R3D_CloseTexturePack
R3DAPI const char *R3D_OpenTexturePack(R3D_TexturePack *pack, const char *path);
R3DAPI void R3D_CloseTexturePack(R3D_TexturePack *pack);

// The entry with this key, -1: none
R3DAPI int R3D_FindTexturePackEntry(const R3D_TexturePack *pack, const char *key, bool isColor);

// The bytes of one level, and of the levels first .. last (first <= last: `last` is the smaller picture)
R3DAPI size_t R3D_GetTexturePackLevelSize(int width, int height, int level);
R3DAPI size_t R3D_GetTexturePackRangeSize(const R3D_TexturePackEntry *e, int first, int last);

// Reads the levels first .. last of an entry into `out`, of R3D_GetTexturePackRangeSize bytes, with one read. Level l then begins at
// offset[l] - offset[last]. From any thread. False when the file can't be read (what is in `out` then is undefined)
R3DAPI bool R3D_ReadTexturePackLevels(const R3D_TexturePack *pack, int entry, int first, int last, void *out);

// Reads a data entry into `out`, of dataSize bytes. From any thread. False for a texture or when the file can't be read
R3DAPI bool R3D_ReadTexturePackData(const R3D_TexturePack *pack, int entry, void *out);

// Writes a pack: Begin, Add for each texture, End. It is written as <path>.partial and gets its name at the end, so a pack
// that is there is replaced as a whole or not at all. Each returns NULL or what went wrong (a constant text); after an
// error only End is left to call
typedef struct {
    void *file;
    char *path, *partial;
    R3D_TexturePackEntry *entries;              // (their keys: owned)
    int count, capacity;
    unsigned long long at;          // bytes written
    const char *error;
} R3D_TexturePackWriter;

R3DAPI const char *R3D_BeginTexturePack(R3D_TexturePackWriter *w, const char *path);

// Whether this texture is written already
R3DAPI bool R3D_IsInTexturePack(const R3D_TexturePackWriter *w, const char *key, bool isColor);

// data: the levels in one piece, the smallest first (R3D_GetTexturePackRangeSize(e, 0, e->levels - 1) bytes). e->offset isn't read
R3DAPI const char *R3D_AddTexturePackLevels(R3D_TexturePackWriter *w, const R3D_TexturePackEntry *e, const void *data);

// Data that isn't a texture, 1 byte or more
R3DAPI const char *R3D_AddTexturePackData(R3D_TexturePackWriter *w, const char *key, const void *data, size_t size);

// keep: the pack is finished and named; else, and after an error, nothing is left of it. Frees the writer
R3DAPI const char *R3D_EndTexturePack(R3D_TexturePackWriter *w, bool keep);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
