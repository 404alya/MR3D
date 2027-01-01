/* r3d_scene_draw.c -- R3D Scene Draws
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_scene_draw.h>
#include <r3d/r3d_draw.h>
#include <raymath.h>
#include <stdlib.h>

bool R3D_AddDrawRanges(R3D_DrawRange **ranges, int *count, int *cap, int group, const R3D_CellItem *items, int itemCount)
{
    for (int k = 0; k < itemCount; k++) {
        const R3D_CellItem *it = &items[k], *last = k ? &items[k - 1] : NULL;
        if (!last || it->big != last->big || it->turned != last->turned || it->cx != last->cx || it->cz != last->cz) {
            if (*count >= *cap) {
                int grow = *cap > 0 ? 2 * *cap : 64;
                R3D_DrawRange *more = realloc(*ranges, sizeof(R3D_DrawRange) * (size_t)grow);
                if (!more) return false;
                *ranges = more;
                *cap = grow;
            }
            (*ranges)[(*count)++] = (R3D_DrawRange){ .group = group, .first = k, .bounds = it->bounds, .cx = it->cx, .cz = it->cz };
        }
        R3D_DrawRange *r = &(*ranges)[*count - 1];
        r->count++;
        r->bounds.min = Vector3Min(r->bounds.min, it->bounds.min);
        r->bounds.max = Vector3Max(r->bounds.max, it->bounds.max);
    }
    return true;
}

R3D_Mesh R3D_GetShadowOnlyMesh(R3D_Mesh m)
{
    switch (m.shadowCastMode) {
    case R3D_SHADOW_CAST_ON_AUTO: m.shadowCastMode = R3D_SHADOW_CAST_ONLY_AUTO; break;
    case R3D_SHADOW_CAST_ON_DOUBLE_SIDED: m.shadowCastMode = R3D_SHADOW_CAST_ONLY_DOUBLE_SIDED; break;
    case R3D_SHADOW_CAST_ON_FRONT_SIDE: m.shadowCastMode = R3D_SHADOW_CAST_ONLY_FRONT_SIDE; break;
    case R3D_SHADOW_CAST_ON_BACK_SIDE: m.shadowCastMode = R3D_SHADOW_CAST_ONLY_BACK_SIDE; break;
    default: break;     // already shadow-only, or no shadow (the caller skips the draw)
    }
    return m;
}

bool R3D_IsDrawInView(const R3D_DrawPass *pass, BoundingBox bounds)
{
    return pass->part == R3D_DRAW_ALL || R3D_FrustumIntersectsBoundingBox(&pass->frustum, bounds);
}

bool R3D_IsDrawSeen(const R3D_DrawPass *pass, BoundingBox bounds, bool moves)
{
    if (pass->part == R3D_DRAW_ALL) return true;
    return R3D_IsDrawInView(pass, bounds) && (moves || !pass->occluders || !R3D_IsBehindBoxes(pass->occluders, bounds));
}

bool R3D_IsDrawSkipped(const R3D_DrawPass *pass, BoundingBox bounds, bool moves, bool shadowOnly)
{
    if (pass->part == R3D_DRAW_ALL) return false;
    const bool camera = !shadowOnly && R3D_IsDrawSeen(pass, bounds, moves);
    return camera != (pass->part == R3D_DRAW_SEEN);
}

void R3D_DrawBoxRange(const R3D_DrawPass *pass, const R3D_DrawRange *R, const R3D_BoxLook *look, R3D_InstanceBuffer unit, bool shadowOnly)
{
    if (shadowOnly && look->noShadow) return;
    if (R3D_IsDrawSkipped(pass, R->bounds, look->moves, shadowOnly)) return;
    if (look->merged && R->mesh.vertexCount <= 0) return;
    // A merged range is its mesh drawn as one instance at the origin: it stays in the instanced draw list, sorted like
    // the cubes (where boxes overlap exactly, the draw order decides which one shows), and the cluster culls it the
    // same way
    R3D_Mesh mesh = look->merged ? R->mesh : look->cube;
    if (look->noShadow) mesh.shadowCastMode = R3D_SHADOW_CAST_DISABLED;
    if (shadowOnly) mesh = R3D_GetShadowOnlyMesh(mesh);
    R3D_BeginCluster(R->bounds);
    if (look->merged) R3D_DrawMeshInstancedEx(mesh, look->material, unit, 0, 1);
    else R3D_DrawMeshInstancedEx(mesh, look->material, look->instances, R->first, R->count);
    R3D_EndCluster();
}

typedef struct { const R3D_DrawPass *pass; const R3D_BoxLevels *levels; const R3D_BoxLook *look; bool cast; } LevelDraw;

// A run of level faces: one face of the cube per instance. It casts no shadow: level 0 is submitted to cast in a frame
// that renders a shadow map
static void DrawLevelRun(void *ctx, const R3D_BoxLevelRun *run)
{
    const LevelDraw *D = ctx;
    const R3D_BoxLevels *L = D->levels;
    if (R3D_IsDrawSkipped(D->pass, run->bounds, D->look->moves, D->cast)) return;
    R3D_Mesh mesh = D->look->cube;
    if (run->face < 6) {        // (a view into the cube's indices: never unloaded)
        mesh.indexOffset += 6 * run->face;
        mesh.indexCount = 6;
    }
    if (!D->cast) mesh.shadowCastMode = R3D_SHADOW_CAST_DISABLED;
    else mesh = R3D_GetShadowOnlyMesh(mesh);        // (streaming: casts for the level 0 that isn't resident)
    R3D_BeginCluster(run->bounds);
    R3D_DrawMeshInstancedEx(mesh, D->look->material, run->face < 6 ? L->faces[run->level - 1] : L->turned[run->level - 1], run->at, run->count);
    R3D_EndCluster();
}

void R3D_DrawBoxScene(const R3D_BoxScene *s, const R3D_DrawPass *pass, const R3D_LevelView *view, bool shadows)
{
    const R3D_BoxLevels *L = s->levels;
    if (!L) view = NULL;
    R3D_BoxLook look = { 0 };
    LevelDraw D = { pass, L, &look, false };
    int next = 0, group = -1;       // next: the first level mesh of a material not drawn yet
    for (int r = 0; r < s->rangeCount; r++) {
        const R3D_DrawRange *R = &s->ranges[r];
        if (R->group != group) {
            group = R->group;
            look = s->look(s->ctx, group);
            while (view && next < L->meshCount && L->meshes[L->order[next]].group < group) next++;
            int from = next;
            while (view && next < L->meshCount && L->meshes[L->order[next]].group == group) next++;
            if (next > from) {
                // (a level the camera doesn't see has nothing for a late draw: it casts no shadow)
                if (pass->part != R3D_DRAW_LATE) R3D_ForBoxLevelRuns(L, view, from, next, false, DrawLevelRun, &D);
                if (shadows && !look.noShadow) {
                    D.cast = true;
                    R3D_ForBoxLevelRuns(L, view, from, next, true, DrawLevelRun, &D);
                    D.cast = false;
                }
            }
        }
        bool far = view && R3D_IsRangeInLevel(L, r);
        R3D_DrawRange streamed;
        if (R->streamed && L && (L->l0 || view)) {
            streamed = *R;
            streamed.mesh = L->l0 ? L->l0[r] : (R3D_Mesh){ 0 };
            R = &streamed;
        }
        if (!far) R3D_DrawBoxRange(pass, R, &look, s->unit, false);
        // (a node that isn't ready: its level 1 casts, above)
        else if (shadows && L->nodes[L->rangeNode[r]].ready) R3D_DrawBoxRange(pass, R, &look, s->unit, true);
    }
}

bool R3D_PickMeshLevels(const R3D_Mesh *meshes, const R3D_Mesh *own, const R3D_MeshLevels *levels, int count, float scale,
                        const R3D_LevelView *view, float dist, R3D_Mesh *out)
{
    bool any = false;
    for (int i = 0; i < count; i++) {
        R3D_Mesh *m = &out[i];
        const R3D_MeshLevels *L = &levels[i];
        *m = meshes[i];
        if (m->vertexOffset != own[i].vertexOffset) continue;
        for (int k = L->levels - 1; k >= 0; k--) {
            if (L->error[k] * scale * view->scale > dist) continue;
            m->indexOffset += L->at[k];
            m->indexCount = L->count[k];
            if (L->count[k] == 0) m->layerMask = 0;      // (nothing left of it at this level)
            any = true;
            break;
        }
    }
    return any;
}

void R3D_DrawModelRange(const R3D_DrawPass *pass, R3D_DrawRange *R, const R3D_ModelLook *look, const R3D_LevelView *view, bool shadows)
{
    R3D_Model model = look->model;
    R3D_Mesh *levels = NULL;
    bool inView = R3D_IsDrawInView(pass, R->bounds), seen = inView && R3D_IsDrawSeen(pass, R->bounds, look->moves);
    if (view && view->scale > 0.0f && inView) {
        // (a level comes at its distance and goes back to the finer one at 0.9 of it)
        float dist = R3D_GetLevelDistance(view, R->bounds);
        R->lodDist = Clamp(R->lodDist, dist, dist / R3D_BOX_LEVEL_HYSTERESIS);
        // (behind a wall too: which level shows afterwards doesn't depend on it)
        if (seen && look->levels && R3D_PickMeshLevels(model.meshes, look->own, look->levels, model.meshCount, R->scale, view, R->lodDist, look->scratch))
            levels = look->scratch;
    }
    // (the camera's draws first; late: what it doesn't see, and the full meshes of what it sees by levels)
    bool draw = pass->part == R3D_DRAW_ALL || seen == (pass->part == R3D_DRAW_SEEN);
    if (!draw && !(levels && shadows && look->castShadow)) return;
    R3D_BeginCluster(R->bounds);
    if (levels && draw) {
        for (int i = 0; (shadows || pass->part == R3D_DRAW_SEEN) && i < model.meshCount; i++) levels[i].shadowCastMode = R3D_SHADOW_CAST_DISABLED;
        model.meshes = levels;
    }
    if (draw) R3D_DrawModelInstancedEx(model, look->instances, R->first, R->count);
    if (levels && shadows && look->castShadow) {        // (the draw above copied the meshes)
        for (int i = 0; i < model.meshCount; i++) levels[i] = R3D_GetShadowOnlyMesh(look->model.meshes[i]);
        model.meshes = levels;
        R3D_DrawModelInstancedEx(model, look->instances, R->first, R->count);
    }
    R3D_EndCluster();
}
