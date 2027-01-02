/* r3d_texture.h -- R3D Texture Module.
 *
 * Copyright (c) 2025-2026 Le Juez Victor
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_texture.h>
#include <glad.h>
#include <stdlib.h>

#include "./modules/r3d_texture.h"
#include "./modules/r3d_driver.h"
#include "./common/r3d_image.h"
#include "./r3d_core_state.h"

// ========================================
// PUBLIC API
// ========================================

Texture2D R3D_LoadTexture(const char* fileName, bool isColor)
{
    return R3D_LoadTextureEx(fileName, R3D.textureWrap, R3D.textureFilter, isColor);
}

Texture2D R3D_LoadTextureEx(const char* fileName, TextureWrap wrap, TextureFilter filter, bool isColor)
{
    Texture2D texture = {0};

    Image image = LoadImage(fileName);
    if (!IsImageValid(image))
    {
        R3D_TRACELOG(LOG_WARNING, "Failed to load texture (path: '%s')", fileName);
        return texture;
    }

    texture = r3d_image_upload(&image, wrap, filter, isColor);

    if (texture.id != 0)
    {
        R3D_TRACELOG(LOG_INFO, "Texture loaded successfully (path: '%s')", fileName);
    }
    else
    {
        R3D_TRACELOG(LOG_WARNING, "Failed to load texture (path: '%s')", fileName);
    }

    UnloadImage(image);

    return texture;
}

Texture2D R3D_LoadTextureFromImage(Image image, bool isColor)
{
    return R3D_LoadTextureFromImageEx(image, R3D.textureWrap, R3D.textureFilter, isColor);
}

Texture2D R3D_LoadTextureFromImageEx(Image image, TextureWrap wrap, TextureFilter filter, bool isColor)
{
    Texture2D texture = r3d_image_upload(&image, wrap, filter, isColor);

    if (texture.id != 0)
    {
        R3D_TRACELOG(LOG_INFO, "Texture loaded successfully from image");
    }
    else
    {
        R3D_TRACELOG(LOG_WARNING, "Failed to load texture from image");
    }

    return texture;
}

Texture2D R3D_LoadTextureFromMemory(const char* fileType, const void* fileData, int dataSize, bool isColor)
{
    return R3D_LoadTextureFromMemoryEx(fileType, fileData, dataSize, R3D.textureWrap, R3D.textureFilter, isColor);
}

Texture2D R3D_LoadTextureFromMemoryEx(const char* fileType, const void* fileData, int dataSize, TextureWrap wrap, TextureFilter filter, bool isColor)
{
    Texture2D texture = {0};

    Image image = LoadImageFromMemory(fileType, fileData, dataSize);
    if (!IsImageValid(image))
    {
        R3D_TRACELOG(LOG_WARNING, "Failed to load texture from memory (type: '%s')", fileType);
        return texture;
    }

    texture = r3d_image_upload(&image, wrap, filter, isColor);

    if (texture.id != 0)
    {
        R3D_TRACELOG(LOG_INFO, "Texture loaded successfully from memory (type: '%s')", fileType);
    }
    else
    {
        R3D_TRACELOG(LOG_WARNING, "Failed to load texture from memory (type: '%s')", fileType);
    }

    UnloadImage(image);

    return texture;
}

bool R3D_GetTextureCompression(void)
{
    return R3D.textureCompression;
}

void R3D_SetTextureCompression(bool enabled)
{
    R3D.textureCompression = enabled;
}

bool R3D_IsTextureBC7Supported(void)
{
    return r3d_image_has_bc7();
}

Texture2D R3D_LoadTextureBC7(int width, int height, int first, int levels, const void* data, const size_t* offsets, TextureWrap wrap, TextureFilter filter, bool isColor)
{
    return r3d_image_load_bc7(width, height, first, levels, data, offsets, wrap, filter, isColor);
}

void R3D_UpdateTextureBC7(Texture2D texture, int first, int levels, const void* data, const size_t* offsets, bool isColor)
{
    if (texture.id == 0) return;
    r3d_image_update_bc7(texture.id, texture.width, texture.height, first, levels, data, offsets, isColor);
}

int R3D_GetTextureLevelsBC7(Texture2D texture)
{
    return (texture.id != 0) ? r3d_image_levels_bc7(texture.id) : 0;
}

bool R3D_ReadTextureBC7(Texture2D texture, int level, void* out, size_t size)
{
    return texture.id != 0 && r3d_image_read_bc7(texture.id, level, out, size);
}

Texture2D R3D_LoadTextureFromPack(const R3D_TexturePack* pack, int entry, int first, const void* data, TextureWrap wrap, TextureFilter filter)
{
    const R3D_TexturePackEntry* e = &pack->entries[entry];
    size_t offsets[R3D_TEXTURE_PACK_LEVELS_MAX] = {0};
    for (int l = 0; l < e->levels; l++)
    {
        offsets[l] = (size_t)(e->offset[l] - e->offset[e->levels - 1]);
    }
    Texture2D texture = R3D_LoadTextureBC7(e->width, e->height, first, e->levels, data, offsets, wrap, filter, e->isColor);
    texture.format = e->format;
    return texture;
}

const char* R3D_AddTextureToPack(R3D_TexturePackWriter* writer, const R3D_TexturePackEntry* entry, Texture2D texture)
{
    R3D_TexturePackEntry e = *entry;
    e.width = texture.width;
    e.height = texture.height;
    e.format = texture.format;
    e.levels = R3D_GetTextureLevelsBC7(texture);
    if (writer->error || e.levels <= 0) return writer->error;

    size_t size = R3D_GetTexturePackRangeSize(&e, 0, e.levels - 1), at = 0;
    unsigned char* data = malloc(size);
    if (!data) return writer->error = "out of memory";

    bool ok = true;
    for (int l = e.levels - 1; ok && l >= 0; l--)
    {
        size_t n = R3D_GetTexturePackLevelSize(e.width, e.height, l);
        ok = R3D_ReadTextureBC7(texture, l, data + at, n);
        at += n;
    }
    if (ok) R3D_AddTexturePackLevels(writer, &e, data);
    else writer->error = "a texture cannot be read back from the graphics card";
    free(data);
    return writer->error;
}

#ifdef R3D_GLES

void* R3D_MapStagingBuffer(R3D_StagingBuffer* buffer, size_t size, size_t keep)
{
    (void)buffer; (void)size; (void)keep;
    return NULL;
}

bool R3D_BindStagingBuffer(R3D_StagingBuffer* buffer)
{
    (void)buffer;
    return false;
}

void R3D_ReleaseStagingBuffer(R3D_StagingBuffer* buffer)
{
    (void)buffer;
}

bool R3D_IsStagingBufferFree(R3D_StagingBuffer* buffer)
{
    (void)buffer;
    return true;
}

void R3D_UnloadStagingBuffer(R3D_StagingBuffer* buffer)
{
    *buffer = (R3D_StagingBuffer){0};
}

int R3D_GetVideoMemory(void)
{
    return 0;
}

#else

void* R3D_MapStagingBuffer(R3D_StagingBuffer* buffer, size_t size, size_t keep)
{
    if (size == 0) return NULL;
    if (buffer->id == 0) glGenBuffers(1, &buffer->id);

    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer->id);
    if (size > buffer->size || (buffer->size > keep && size <= keep))
    {
        // ("read", though it is only written: NVIDIA's driver then keeps it in ordinary memory. With GL_STREAM_DRAW it
        // begins in video memory, and moving it out took the first upload 180 ms)
        size_t wanted = (size > keep) ? size : keep;
        glBufferData(GL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)wanted, NULL, GL_STREAM_READ);
        buffer->size = wanted;
    }
    // (unsynchronized: R3D_IsStagingBufferFree said that the GPU is done with it)
    void* data = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, (GLsizeiptr)size, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (!data) buffer->size = 0;    // (out of memory, maybe: the next call makes it anew)
    return data;
}

bool R3D_BindStagingBuffer(R3D_StagingBuffer* buffer)
{
    if (buffer->id == 0) return false;
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer->id);
    return glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER) == GL_TRUE;
}

void R3D_ReleaseStagingBuffer(R3D_StagingBuffer* buffer)
{
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (buffer->fence) glDeleteSync((GLsync)buffer->fence);
    buffer->fence = (void*)glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!buffer->fence) glFinish(); // (nothing to ask later: the buffer must be free now)
}

bool R3D_IsStagingBufferFree(R3D_StagingBuffer* buffer)
{
    if (!buffer->fence) return true;
    GLenum state = glClientWaitSync((GLsync)buffer->fence, 0, 0);
    if (state == GL_TIMEOUT_EXPIRED) return false;
    if (state == GL_WAIT_FAILED) glFinish();
    glDeleteSync((GLsync)buffer->fence);
    buffer->fence = NULL;
    return true;
}

void R3D_UnloadStagingBuffer(R3D_StagingBuffer* buffer)
{
    if (buffer->fence) glDeleteSync((GLsync)buffer->fence);
    if (buffer->id != 0) glDeleteBuffers(1, &buffer->id);
    *buffer = (R3D_StagingBuffer){0};
}

int R3D_GetVideoMemory(void)
{
    if (!r3d_driver_check_ext("GL_NVX_gpu_memory_info")) return 0;
    GLint kib = 0;
    glGetIntegerv(0x9047, &kib); // GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX
    return kib / 1024;
}

#endif // R3D_GLES

void R3D_SetTextureSource(R3D_TextureSource source, void* ctx)
{
    R3D.textureSource = source;
    R3D.textureSourceCtx = ctx;
}

void R3D_SetTextureSink(R3D_TextureSink sink, void* ctx)
{
    R3D.textureSink = sink;
    R3D.textureSinkCtx = ctx;
}

void R3D_ReplaceTextureImage(Texture2D texture, Image image, bool isColor)
{
    if (texture.id == 0 || !IsImageValid(image)) return;
    r3d_image_replace(texture.id, &image, isColor);
}

void R3D_UnloadTexture(Texture2D texture)
{
    if (texture.id == 0 || r3d_texture_is_default(texture.id))
    {
        return;
    }

    UnloadTexture(texture);
}
