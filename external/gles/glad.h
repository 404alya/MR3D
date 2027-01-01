/* glad.h -- the OpenGL header of an OpenGL ES 3.0 build: a web build (WebGL 2 through Emscripten) or Android.
 *
 * CMakeLists.txt puts this folder in front of
 * external/glad when the compiler is Emscripten or the Android NDK's, so every `#include <glad.h>` finds it.
 * It declares OpenGL ES 3.0 and adds what R3D's shared code names beyond it:
 *   - enums ES 3.0 has no use for, so tables and switches compile unchanged;
 *   - the few desktop calls with an exact ES equivalent.
 * Calls without an equivalent are left out on purpose: using one is a compile error.
 */

#ifndef R3D_GLES_GLAD_H
#define R3D_GLES_GLAD_H

#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#   error "external/gles/glad.h is for Emscripten and Android builds only"
#endif

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

/* The switches R3D's C code tests (shaders test GL_ES).
 * R3D_GLES: what OpenGL ES 3.0 lacks. Both builds take this one path, so it is tested in two places.
 * R3D_WEB:  only what a browser adds to that (its own header, the names of its extensions) */
#define R3D_GLES 1
#ifdef __EMSCRIPTEN__
#   define R3D_WEB 1
#   define R3D_EXT_BLEND_FUNC_EXTENDED "GL_WEBGL_blend_func_extended"
#else
#   define R3D_EXT_BLEND_FUNC_EXTENDED "GL_EXT_blend_func_extended"
#endif

/* Whether R3D draws on a phone's GPU: always on Android; a web page runs on phones and computers, so there
 * the program says it (R3D_HINT_PHONE_GPU). It decides what saves time on the one and costs time on the
 * other, never the picture */
#ifdef R3D_WEB
#   define R3D_PHONE_GPU (R3D_HINT(R3D_HINT_PHONE_GPU) != 0)
#else
#   define R3D_PHONE_GPU 1
#endif

/* === Enums OpenGL ES 3.0 lacks, kept for tables and switches === */

#define GL_TEXTURE_1D                   0x0DE0
#define GL_TEXTURE_CUBE_MAP_ARRAY       0x9009
#define GL_POLYGON_OFFSET_POINT         0x2A01
#define GL_POLYGON_OFFSET_LINE          0x2A02
#define GL_R16                          GL_R16_EXT      // EXT_texture_norm16
#define GL_RG16                         GL_RG16_EXT
#define GL_RGB16                        GL_RGB16_EXT
#define GL_RGBA16                       GL_RGBA16_EXT
#define GL_SRC1_COLOR                   0x88F9          // WEBGL_blend_func_extended
#define GL_SRC1_ALPHA                   0x8589
#define GL_MIRROR_CLAMP_TO_EDGE         0x8743
#define GL_COMPRESSED_RGBA_BPTC_UNORM   0x8E8C
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D

/* === Texture targets ===
 *
 * A 1D texture is a 2D texture of height 1, a cube map array a 2D array with six layers
 * per cube (+X -X +Y -Y +Z -Z, GL's layer-face order); shaders/include/lib/cube_array.glsl
 * chooses the face. The target is a compile-time constant in almost every call.
 *
 * OpenGL ES 3.2 (most Android phones) has cube map arrays: there they stay what they are, and the
 * hardware chooses the face and filters across the edges, which the shader's own code took most of
 * the ambient pass for. r3d_gles_cube_arrays is set once, before the first array texture (r3d_driver_init).
 *
 * Not on a Qualcomm GPU (Adreno; seen on an Adreno 620, driver of 2020-11): the ambient light read
 * from its cube map arrays is black, though they hold the right picture, and right from 2D arrays.
 * The same driver ignores the layer that glBlitFramebuffer draws into (it always writes layer 0):
 * r3d_gles_layer_blits is 0 there, and shadow maps are copied by a draw (r3d_light.c).
 */

#ifdef R3D_WEB
#   define r3d_gles_cube_arrays 0       // (WebGL 2 is OpenGL ES 3.0)
#   define r3d_gles_layer_blits 1       // (a browser hides which GPU it draws with)
#else
    extern int r3d_gles_cube_arrays;
    extern int r3d_gles_layer_blits;
#endif

static inline GLenum r3d_web_target(GLenum target)
{
    return (target == GL_TEXTURE_1D) ? GL_TEXTURE_2D
         : (target == GL_TEXTURE_CUBE_MAP_ARRAY && !r3d_gles_cube_arrays) ? GL_TEXTURE_2D_ARRAY : target;
}

#define glBindTexture(target, texture)          glBindTexture(r3d_web_target(target), texture)
#define glTexParameteri(target, pname, param)   glTexParameteri(r3d_web_target(target), pname, param)
#define glTexImage3D(target, ...)               glTexImage3D(r3d_web_target(target), __VA_ARGS__)
#define glTexSubImage3D(target, ...)            glTexSubImage3D(r3d_web_target(target), __VA_ARGS__)
#define glCopyTexSubImage3D(target, ...)        glCopyTexSubImage3D(r3d_web_target(target), __VA_ARGS__)
#define glTexImage1D(target, level, internal, w, border, format, type, data) \
    glTexImage2D(r3d_web_target(target), level, internal, w, 1, border, format, type, data)
#define glTexSubImage1D(target, level, x, w, format, type, data) \
    glTexSubImage2D(r3d_web_target(target), level, x, 0, w, 1, format, type, data)

/* === Calls with an exact equivalent === */

#define glDepthRange(zNear, zFar)   glDepthRangef((GLfloat)(zNear), (GLfloat)(zFar))
#define glDrawBuffer(buffer)        do { const GLenum r3d__b = (buffer); glDrawBuffers(1, &r3d__b); } while (0)

#endif // R3D_GLES_GLAD_H
