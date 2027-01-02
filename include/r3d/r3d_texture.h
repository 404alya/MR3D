/* r3d_texture.h -- R3D Texture Module.
 *
 * Copyright (c) 2025-2026 Le Juez Victor
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#ifndef R3D_TEXTURE_H
#define R3D_TEXTURE_H

#include "./r3d_platform.h"
#include "./r3d_texture_pack.h"
#include <raylib.h>
#include <stddef.h>

/**
 * @defgroup Texture
 * @{
 */

// ========================================
// CALLBACKS
// ========================================

/**
 * @brief Supplies a ready texture for a model file (R3D_SetTextureSource).
 *
 * @param ctx The pointer given with the callback.
 * @param key What the texture is made of: the kind of map, then the names of its images as the model file
 *        has them, separated by '|'. Kinds: "albedo", "emission" and "normal" (one name); "orm" (occlusion,
 *        roughness, metalness), "orm-gltf" (occlusion, roughness and metalness in one image) and
 *        "orm-shininess" (as "orm", the roughness image inverted), with three names, empty where the material
 *        has no such image. An image inside the model file is "*<index>:<bytes>".
 * @param wrap The wrap mode the texture must have.
 * @param filter The filter mode the texture must have.
 * @param isColor Whether the texture must be an sRGB one.
 * @param out The texture; it belongs to the model from then on.
 * @return False to have the model's images loaded as usual.
 */
typedef bool (*R3D_TextureSource)(void* ctx, const char* key, TextureWrap wrap, TextureFilter filter, bool isColor, Texture2D* out);

/**
 * @brief Is told of a compressed texture of a model file (R3D_SetTextureSink). The texture stays the model's.
 */
typedef void (*R3D_TextureSink)(void* ctx, const char* key, Texture2D texture, bool isColor);

// ========================================
// PUBLIC API
// ========================================

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Loads a texture from the specified file path.
 *
 * If 'isColor' is true, the texture is loaded using the currently defined color space (sRGB by default).
 * The wrap and filter modes are taken from the current global default state.
 *
 * @param fileName The path to the texture file.
 * @param isColor Whether the texture should be treated as color data.
 * @return The loaded texture.
 */
R3DAPI Texture2D R3D_LoadTexture(const char* fileName, bool isColor);

/**
 * @brief Loads a texture from the specified file path.
 *
 * If 'isColor' is true, the texture is loaded using the currently defined color space (sRGB by default).
 *
 * @param fileName The path to the texture file.
 * @param wrap The texture wrap mode.
 * @param filter The texture filter mode.
 * @param isColor Whether the texture should be treated as color data.
 * @return The loaded texture.
 */
R3DAPI Texture2D R3D_LoadTextureEx(const char* fileName, TextureWrap wrap, TextureFilter filter, bool isColor);

/**
 * @brief Loads a texture from the specified image.
 *
 * If 'isColor' is true, the texture is loaded using the currently defined color space (sRGB by default).
 * The wrap and filter modes are taken from the current global default state.
 *
 * @param image The source image.
 * @param isColor Whether the texture should be treated as color data.
 * @return The loaded texture.
 */
R3DAPI Texture2D R3D_LoadTextureFromImage(Image image, bool isColor);

/**
 * @brief Loads a texture from the specified image.
 *
 * If 'isColor' is true, the texture is loaded using the currently defined color space (sRGB by default).
 *
 * @param image The source image.
 * @param wrap The texture wrap mode.
 * @param filter The texture filter mode.
 * @param isColor Whether the texture should be treated as color data.
 * @return The loaded texture.
 */
R3DAPI Texture2D R3D_LoadTextureFromImageEx(Image image, TextureWrap wrap, TextureFilter filter, bool isColor);

/**
 * @brief Loads a texture directly from memory.
 *
 * If 'isColor' is true, the texture is loaded using the currently defined color space (sRGB by default).
 * The wrap and filter modes are taken from the current global default state.
 *
 * @param fileType The file type/extension used to interpret the data.
 * @param fileData A pointer to the file data in memory.
 * @param dataSize The size of the file data in bytes.
 * @param isColor Whether the texture should be treated as color data.
 * @return The loaded texture.
 */
R3DAPI Texture2D R3D_LoadTextureFromMemory(const char* fileType, const void* fileData, int dataSize, bool isColor);

/**
 * @brief Loads a texture directly from memory.
 *
 * If 'isColor' is true, the texture is loaded using the currently defined color space (sRGB by default).
 *
 * @param fileType The file type/extension used to interpret the data.
 * @param fileData A pointer to the file data in memory.
 * @param dataSize The size of the file data in bytes.
 * @param wrap The texture wrap mode.
 * @param filter The texture filter mode.
 * @param isColor Whether the texture should be treated as color data.
 * @return The loaded texture.
 */
R3DAPI Texture2D R3D_LoadTextureFromMemoryEx(const char* fileType, const void* fileData, int dataSize, TextureWrap wrap, TextureFilter filter, bool isColor);

/**
 * @brief Stores the textures loaded from now on compressed (off by default).
 *
 * An uncompressed 8-bit RGB or RGBA image of at least 128 x 128 texels, loaded with a filter other than
 * TEXTURE_FILTER_POINT (by the functions above or with a model), is compressed on the GPU to BC7: a
 * quarter of the video memory, with a small loss. Everything else is stored as before, and so is
 * everything on a GPU without BC7. The texture's `format` stays the image's; its pixels can't be changed
 * with raylib's UpdateTexture (R3D_ReplaceTextureImage replaces them all).
 */
R3DAPI void R3D_SetTextureCompression(bool enabled);
R3DAPI bool R3D_GetTextureCompression(void);

/**
 * @brief Whether this GPU has BC7 textures (never on OpenGL ES or the web). Needs R3D_Init.
 */
R3DAPI bool R3D_IsTextureBC7Supported(void);

/**
 * @brief Loads a BC7 texture from stored levels.
 *
 * A level of w x h texels has ((w + 3) / 4) * ((h + 3) / 4) * 16 bytes, as R3D_ReadTextureBC7 returns them.
 * The texture's levels are `first` .. `levels - 1` of the picture; its `width` and `height` are always those of
 * the whole picture (level 0), its `format` is RGBA8 and its `mipmaps` 1, as for a texture compressed at load.
 *
 * @param width The width of level 0.
 * @param height The height of level 0.
 * @param first The first (largest) level to load, 0 for the whole texture.
 * @param levels How many levels the whole texture has, those before `first` included.
 * @param data The stored levels, or NULL: read from the buffer bound to GL_PIXEL_UNPACK_BUFFER.
 * @param offsets Per level of the whole texture where it begins in `data` (those before `first` aren't read).
 * @param wrap The texture wrap mode.
 * @param filter The texture filter mode.
 * @param isColor Whether the texture is an sRGB one.
 * @return The texture; its id is 0 on a GPU without BC7 or for a size or level count no texture has.
 */
R3DAPI Texture2D R3D_LoadTextureBC7(int width, int height, int first, int levels, const void* data, const size_t* offsets, TextureWrap wrap, TextureFilter filter, bool isColor);

/**
 * @brief Defines the levels of a BC7 texture again, from another `first` on.
 *
 * The texture keeps its id, wrap and filter; the memory of larger levels it had is given back. The parameters
 * are those of R3D_LoadTextureBC7.
 */
R3DAPI void R3D_UpdateTextureBC7(Texture2D texture, int first, int levels, const void* data, const size_t* offsets, bool isColor);

/**
 * @brief How many levels a BC7 texture has, 0 for a texture that isn't stored as BC7.
 */
R3DAPI int R3D_GetTextureLevelsBC7(Texture2D texture);

/**
 * @brief Reads one level of a BC7 texture back, as it is stored.
 *
 * @return False when the texture isn't BC7, has no such level, or the level doesn't have `size` bytes.
 */
R3DAPI bool R3D_ReadTextureBC7(Texture2D texture, int level, void* out, size_t size);

/**
 * @brief Loads a texture from an open texture pack.
 *
 * @param pack The pack.
 * @param entry A texture of the pack (R3D_FindTexturePackEntry).
 * @param first The largest level to load, 0 for the whole texture.
 * @param data The levels from `first` on as R3D_ReadTexturePackLevels reads them, which another thread can do before.
 * @param wrap The texture wrap mode.
 * @param filter The texture filter mode.
 * @return The texture, with the pixel format of the image it was made from; its id is 0 when it can't be made.
 */
R3DAPI Texture2D R3D_LoadTextureFromPack(const R3D_TexturePack* pack, int entry, int first, const void* data, TextureWrap wrap, TextureFilter filter);

/**
 * @brief Writes a BC7 texture into a texture pack, all its levels as they are stored.
 *
 * @param writer The pack being written.
 * @param entry Its key, isColor, solid and source fields; the others are the texture's.
 * @param texture The texture. One that isn't stored as BC7 is left out without an error.
 * @return NULL or what went wrong (a constant text, also in the writer).
 */
R3DAPI const char* R3D_AddTextureToPack(R3D_TexturePackWriter* writer, const R3D_TexturePackEntry* entry, Texture2D texture);

/**
 * @brief Memory a texture's levels are written into, by any thread, and uploaded from without waiting for the GPU.
 *
 * One use: R3D_MapStagingBuffer, write, R3D_BindStagingBuffer, R3D_UpdateTextureBC7 with `data` NULL and offsets into
 * the buffer (any number of them), R3D_ReleaseStagingBuffer; again once R3D_IsStagingBufferFree. All of them on the
 * thread that draws. Zero-initialised before its first use; the fields are R3D's. None on OpenGL ES or the web.
 */
typedef struct R3D_StagingBuffer {
    unsigned int id;
    size_t size;
    void* fence;
} R3D_StagingBuffer;

/**
 * @brief The buffer's memory, of at least `size` bytes, for writing only. NULL: there is none.
 *
 * Only for a new buffer or one that R3D_IsStagingBufferFree says is free: it doesn't wait for the GPU.
 * It grows as needed, and shrinks to `keep` bytes when it has more and `size` fits into them.
 */
R3DAPI void* R3D_MapStagingBuffer(R3D_StagingBuffer* buffer, size_t size, size_t keep);

/**
 * @brief Ends the writing and makes the buffer the source of the uploads that follow.
 *
 * @return False when what was written is lost: nothing may be uploaded from it. R3D_ReleaseStagingBuffer follows
 *         either way.
 */
R3DAPI bool R3D_BindStagingBuffer(R3D_StagingBuffer* buffer);

/**
 * @brief After the uploads: the buffer is no longer their source, and free when the GPU has read it.
 */
R3DAPI void R3D_ReleaseStagingBuffer(R3D_StagingBuffer* buffer);

/**
 * @brief Whether the GPU is done with what was uploaded from the buffer. Never waits.
 */
R3DAPI bool R3D_IsStagingBufferFree(R3D_StagingBuffer* buffer);

/**
 * @brief Frees the buffer, mapped or not.
 */
R3DAPI void R3D_UnloadStagingBuffer(R3D_StagingBuffer* buffer);

/**
 * @brief The GPU's own memory in MiB, 0 when the driver doesn't say (GL_NVX_gpu_memory_info).
 */
R3DAPI int R3D_GetVideoMemory(void);

/**
 * @brief Sets who is asked for the textures of the model files loaded from now on (NULL: nobody).
 *
 * Asked once per texture, on the calling thread and before an image is read, while texture compression is on
 * and the filter isn't TEXTURE_FILTER_POINT. A texture it supplies costs no image. Must not load models itself.
 */
R3DAPI void R3D_SetTextureSource(R3D_TextureSource source, void* ctx);

/**
 * @brief Sets who is told of the compressed textures of the model files loaded from now on (NULL: nobody).
 *
 * Called on the calling thread, per model file in the order of its materials, once per texture. Must not load
 * models itself.
 */
R3DAPI void R3D_SetTextureSink(R3D_TextureSink sink, void* ctx);

/**
 * @brief Gives a texture new pixels, stored uncompressed, with a new mipmap chain.
 *
 * The texture keeps its id, wrap and filter.
 */
R3DAPI void R3D_ReplaceTextureImage(Texture2D texture, Image image, bool isColor);

/**
 * @brief Unloads a texture.
 *
 * This function calls raylib's `UnloadTexture` internally, while ensuring that
 * the provided texture is not an internal r3d texture.
 *
 * @param texture The texture to unload.
 */
R3DAPI void R3D_UnloadTexture(Texture2D texture);

#ifdef __cplusplus
} // extern "C"
#endif

/** @} */ // end of Texture

#endif // R3D_TEXTURE_H
