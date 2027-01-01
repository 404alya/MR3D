/* r3d_box_mesh.c -- R3D Box Meshes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_box_mesh.h>
#include <r3d/r3d_vertex.h>
#include <raymath.h>
#include <stddef.h>

#include "./common/r3d_box_list.h"

// A direction given in a turned box's own frame, in the world
static inline Vector3 TurnedDir(const R3D_TurnedBox *t, float x, float y, float z)
{
    return (Vector3){ t->axis[0].x * x + t->axis[1].x * y + t->axis[2].x * z,
                      t->axis[0].y * x + t->axis[1].y * y + t->axis[2].y * z,
                      t->axis[0].z * x + t->axis[1].z * y + t->axis[2].z * z };
}

void R3D_AppendTurnedBox(R3D_MeshData *md, const R3D_TurnedBox *t, const R3D_MeshData *cube)
{
    Quaternion q = TurnRotation(t->rotationDeg);
    Vector3 qv = { q.x, q.y, q.z };
    for (int f = 0; f < 6; f++) {
        unsigned int base = (unsigned int)md->vertexCount;
        for (int c = 0; c < 4; c++) {
            R3D_Vertex vx = cube->vertices[f * 4 + c];
            Vector3 v = { vx.position.x * t->size.x, vx.position.y * t->size.y, vx.position.z * t->size.z };
            Vector3 tv = Vector3Scale(Vector3CrossProduct(qv, v), 2.0f);
            vx.position = Vector3Add(Vector3Add(Vector3Add(v, Vector3Scale(tv, q.w)), Vector3CrossProduct(qv, tv)), t->center);
            Vector3 n = R3D_UnpackNormal(vx.normal);
            Vector4 tg = R3D_UnpackTangent(vx.tangent);
            Vector3 tn = TurnedDir(t, tg.x, tg.y, tg.z);
            R3D_PackNormal(vx.normal, TurnedDir(t, n.x, n.y, n.z));
            R3D_PackTangent(vx.tangent, (Vector4){ tn.x, tn.y, tn.z, tg.w });
            md->vertices[md->vertexCount++] = vx;
        }
        for (int j = 0; j < 6; j++) md->indices[md->indexCount++] = base + cube->indices[f * 6 + j] - (unsigned int)(f * 4);
    }
}

bool R3D_MakeBoxMeshData(const R3D_BoxList *d, const R3D_CellItem *items, int count, const unsigned char *hidden,
                         const R3D_MeshData *cube, const int *keys, R3D_BoxVertexFn mark, R3D_MeshData *out, int *visibleFaces)
{
    int visible = 0;
    for (int k = 0; k < count; k++)
        for (int f = 0; f < 6; f++) visible += !(hidden[items[k].index] >> f & 1);
    *visibleFaces = visible;
    *out = (R3D_MeshData){ 0 };
    if (visible == 0) return true;
    R3D_MeshData md = R3D_LoadMeshData(4 * visible, 6 * visible);
    if (!md.vertices || !md.indices) {
        R3D_UnloadMeshData(md);
        return false;
    }
    for (int k = 0; k < count; k++) {
        const BoundingBox *B = &d->bounds[items[k].index];
        const R3D_TurnedBox *t = TurnedOf(d, items[k].index);
        int key = keys ? keys[items[k].index] : 0;
        if (t) {
            int first = md.vertexCount;
            R3D_AppendTurnedBox(&md, t, cube);
            for (int v = 0; key > 0 && v < 24; v++) {
                const R3D_Vertex *cv = &cube->vertices[v];
                mark(&md.vertices[first + v], key, FaceOfNormal(R3D_UnpackNormal(cv->normal)), cv->position);
            }
            continue;
        }
        Vector3 pos = Vector3Scale(Vector3Add(B->min, B->max), 0.5f), scl = Vector3Subtract(B->max, B->min);
        for (int f = 0; f < 6; f++) {
            if (hidden[items[k].index] >> f & 1) continue;
            unsigned int base = (unsigned int)md.vertexCount;
            for (int c = 0; c < 4; c++) {
                R3D_Vertex vx = cube->vertices[f * 4 + c];
                if (key > 0) mark(&vx, key, FaceOfNormal(R3D_UnpackNormal(vx.normal)), vx.position);
                vx.position = (Vector3){ pos.x + vx.position.x * scl.x, pos.y + vx.position.y * scl.y, pos.z + vx.position.z * scl.z };
                md.vertices[md.vertexCount++] = vx;
            }
            for (int j = 0; j < 6; j++) md.indices[md.indexCount++] = base + cube->indices[f * 6 + j] - (unsigned int)(f * 4);
        }
    }
    *out = md;
    return true;
}

bool R3D_LoadBoxInstances(const R3D_BoxList *d, const R3D_CellItem *items, int count, const int *keys, R3D_InstanceBuffer *out)
{
    bool turned = false;
    for (int k = 0; k < count && !turned; k++) turned = items[k].turned;
    R3D_InstanceFlags flags = R3D_INSTANCE_POSITION | R3D_INSTANCE_SCALE | (turned ? R3D_INSTANCE_ROTATION : 0) |
                              (keys ? R3D_INSTANCE_CUSTOM : 0);
    R3D_InstanceBuffer B = R3D_LoadInstanceBuffer(count, flags);
    *out = B;
    if (B.capacity < count) return false;
    Vector3 *pos = R3D_MapInstances(B, R3D_INSTANCE_POSITION, false);
    Vector3 *scl = R3D_MapInstances(B, R3D_INSTANCE_SCALE, false);
    Quaternion *rot = turned ? R3D_MapInstances(B, R3D_INSTANCE_ROTATION, false) : NULL;
    Vector4 *cus = keys ? R3D_MapInstances(B, R3D_INSTANCE_CUSTOM, false) : NULL;
    bool ok = pos && scl && (!turned || rot) && (!keys || cus);
    for (int k = 0; k < count && ok && cus; k++) cus[k] = (Vector4){ (float)keys[items[k].index], 1.0f, 0.0f, 0.0f };
    if (cus) R3D_UnmapInstances(B, R3D_INSTANCE_CUSTOM);
    for (int k = 0; k < count && ok; k++) {
        const R3D_TurnedBox *t = TurnedOf(d, items[k].index);
        if (t) {
            pos[k] = t->center;
            scl[k] = t->size;
            rot[k] = TurnRotation(t->rotationDeg);
            continue;
        }
        const BoundingBox *b = &d->bounds[items[k].index];
        pos[k] = Vector3Scale(Vector3Add(b->min, b->max), 0.5f);
        scl[k] = Vector3Subtract(b->max, b->min);
        if (rot) rot[k] = QuaternionIdentity();
    }
    R3D_UnmapInstances(B, (pos ? R3D_INSTANCE_POSITION : 0) | (scl ? R3D_INSTANCE_SCALE : 0) | (rot ? R3D_INSTANCE_ROTATION : 0));
    return ok;
}

void R3D_MakeTurnedBox(BoundingBox written, Vector3 rotationDeg, R3D_TurnedBox *t, BoundingBox *aabb)
{
    BoundingBox w = { Vector3Min(written.min, written.max), Vector3Max(written.min, written.max) };
    t->center = Vector3Scale(Vector3Add(w.min, w.max), 0.5f);
    t->size = Vector3Subtract(w.max, w.min);
    t->rotationDeg = rotationDeg;
    Matrix m = QuaternionToMatrix(TurnRotation(rotationDeg));
    t->axis[0] = (Vector3){ m.m0, m.m1, m.m2 };
    t->axis[1] = (Vector3){ m.m4, m.m5, m.m6 };
    t->axis[2] = (Vector3){ m.m8, m.m9, m.m10 };
    Vector3 h = Vector3Scale(t->size, 0.5f);
    *aabb = (BoundingBox){ { INFINITY, INFINITY, INFINITY }, { -INFINITY, -INFINITY, -INFINITY } };
    for (int c = 0; c < 8; c++) {
        float x = c & 1 ? h.x : -h.x, y = c & 2 ? h.y : -h.y, z = c & 4 ? h.z : -h.z;
        Vector3 q = Vector3Add(t->center, (Vector3){ t->axis[0].x * x + t->axis[1].x * y + t->axis[2].x * z,
                                                     t->axis[0].y * x + t->axis[1].y * y + t->axis[2].y * z,
                                                     t->axis[0].z * x + t->axis[1].z * y + t->axis[2].z * z });
        aabb->min = Vector3Min(aabb->min, q);
        aabb->max = Vector3Max(aabb->max, q);
    }
}
