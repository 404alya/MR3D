/* es_prelude.glsl -- What an OpenGL ES build (web, Android) puts in place of a shader's "#version 330 core" line
 *
 * The shaders are written once, for desktop GLSL
 * 3.30; compile_shader() (src/modules/r3d_shader.c) swaps the line for this text, and
 * check_r3d_shaders.py --es does the same. GLSL ES defines GL_ES, which is what shared
 * shader code tests.
 */

#version 300 es

precision highp float;
precision highp int;
precision highp sampler2D;
precision highp usampler2D;
precision highp sampler3D;
precision highp samplerCube;
precision highp sampler2DArray;
precision highp sampler2DArrayShadow;

// Only full-screen passes use it, and their vertices all have w = 1: perspective-correct
// interpolation gives the same values
#define noperspective
