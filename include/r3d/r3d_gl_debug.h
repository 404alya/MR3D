/* r3d_gl_debug.h -- R3D OpenGL State and Error Log
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#ifndef R3D_GL_DEBUG_H
#define R3D_GL_DEBUG_H

#include "./r3d_platform.h"
#include <raylib.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// "Shadow pancaking", once after R3D_Init: GL_DEPTH_CLAMP. The sun's shadow map only reaches a limited distance toward
// the sun, so parts of tall casters beyond its near plane would be clipped and their shadows pop as the camera turns;
// with depth clamp they are flattened onto the near plane. Side effect: geometry closer than the camera's near plane is
// clamped rather than cut away. Also logs the window framebuffer's sample count and the pending GL errors.
R3DAPI void R3D_EnableShadowPancaking(void);

// Logs each pending glGetError code at `logLevel` ("R3D: GL error <where>: GL_INVALID_OPERATION (0x0502)"), or
// "GL errors <where>: none", and returns how many there were. GL keeps only the first error of each kind until it is
// read, so `where` names everything since the previous check. Needs a window, not R3D_Init.
R3DAPI int R3D_LogGLErrors(int logLevel, const char *where);

// GL debug output through TraceLog: GL_KHR_debug, else GL_ARB_debug_output, synchronous, every severity but
// notifications. getProc is the window library's GL loader (glfwGetProcAddress). Each message id is logged its first 3
// times. Needs a window, not R3D_Init. Returns 0: on with GL_KHR_debug, 1: on with GL_ARB_debug_output, 2: the driver
// has neither (logged). R3D_EndGLDebugOutput turns it off: call it before CloseWindow.
R3DAPI unsigned char R3D_BeginGLDebugOutput(void *(*getProc)(const char *name));
R3DAPI void R3D_EndGLDebugOutput(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
