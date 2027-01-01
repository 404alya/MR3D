/* r3d_lampgrid.h -- Internal R3D lamp grid module: which spot and point lights reach a place
 *
 * The forward render path looks its lamps up by place (docs/render_paths.md): cells in the
 * world around the camera, each with the strongest lamps that reach it.
 */

#ifndef R3D_MODULE_LAMPGRID_H
#define R3D_MODULE_LAMPGRID_H

#include <raylib.h>
#include <stdbool.h>
#include <glad.h>

/*
 * Brings the grid up to date with R3D_MOD_LIGHT.listLamps around `eye`. Returns whether there is one:
 * false until the first lamp, and nothing is created then. Does no work while neither a lamp nor the
 * camera's cell changed.
 */
bool r3d_lampgrid_update(Vector3 eye);

/* The grid's corner in the world, 1 / cell size */
Vector4 r3d_lampgrid_origin(void);

/*
 * What the shader needs beyond a cell's first texel (R3D_LIT_LAMP_MORE, _FADES): whether a cell ever had
 * more than 8 lamps, ever left one out. They stay true, so that a moving camera doesn't switch programs.
 */
bool r3d_lampgrid_has_more(void);
bool r3d_lampgrid_has_fades(void);

GLuint r3d_lampgrid_cells(void);    //< GL_TEXTURE_3D, RGBA32UI: two texels per cell, the second half a row further. Each 8 lamp numbers of 15 bits, strongest first, 0x7FFF: none; the top bit of the 8th: the second texel has more
GLuint r3d_lampgrid_corners(void);  //< GL_TEXTURE_3D, RG32UI, laid out the same: for each lamp 8 bits, a corner of the cell each: 0 where a cell around it leaves the lamp out
GLuint r3d_lampgrid_lamps(void);    //< GL_TEXTURE_2D, RGBA32F: 12 texels per lamp, 64 lamps to a row

void r3d_lampgrid_quit(void);

#endif // R3D_MODULE_LAMPGRID_H
