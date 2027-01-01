/* r3d_cells.h -- R3D Cells
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// Sorts a scene's objects into square cells on the ground, so that each cell of a group can be one draw with bounds of
// its own (culled apart), without more draws than are worth it.
#ifndef R3D_CELLS_H
#define R3D_CELLS_H

#include "./r3d_platform.h"
#include <raylib.h>

// By group, then big (wider than a cell in x or z: one draw per group), then turned (0 or 1, the caller's: a second
// kind within the group), then cell, then index (which keeps the caller's order within a draw)
typedef struct { int group, big, turned, cx, cz, index; BoundingBox bounds; } R3D_CellItem;

#ifdef __cplusplus
extern "C" {
#endif

// An object in its cell (by the middle of its bounds); turned 0
R3DAPI R3D_CellItem R3D_MakeCellItem(int group, int index, BoundingBox bounds, float cell);

// The order above, for qsort
R3DAPI int R3D_CompareCellItems(const void *a, const void *b);

// Sorts them, and joins sparse cells: up to 4 x 4 cells with few objects of a kind get one cell. Many: on several threads
R3DAPI void R3D_SortCellItems(R3D_CellItem *items, int count);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
