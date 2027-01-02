/* r3d_prepared_mesh.c -- R3D Prepared Meshes
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// See r3d_prepared_mesh.h
#include <r3d/r3d_prepared_mesh.h>
#include <r3d/r3d_vertex.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// Stored data: STORE_HEAD numbers (STORE_VERSION, R3D_LOD_VERSION, how many meshes), then per mesh STORE_MESH (its number,
// its hash in two, its uvDensity, how many levels), per level its index count and error, and the indices of all its
// levels. All numbers are 32 bits
#define STORE_VERSION   1           // raised with any change of this, of the hash, or of the density
#define STORE_HEAD      3
#define STORE_MESH      5

float R3D_GetMeshUvDensity(const R3D_MeshData *md, const uint32_t *indices, int count)
{
    double least = INFINITY;
    for (int t = 0; t + 2 < count; t += 3) {
        const R3D_Vertex *v[3] = { &md->vertices[indices[t]], &md->vertices[indices[t + 1]], &md->vertices[indices[t + 2]] };
        Vector2 uv[3] = { R3D_UnpackTexCoord(v[0]->texcoord), R3D_UnpackTexCoord(v[1]->texcoord), R3D_UnpackTexCoord(v[2]->texcoord) };
        double a[3] = { (double)v[1]->position.x - v[0]->position.x, (double)v[1]->position.y - v[0]->position.y,
                        (double)v[1]->position.z - v[0]->position.z };
        double b[3] = { (double)v[2]->position.x - v[0]->position.x, (double)v[2]->position.y - v[0]->position.y,
                        (double)v[2]->position.z - v[0]->position.z };
        double aa = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
        if (!(aa > 0.0)) continue;
        // (in the triangle's plane: x along its first edge, y across it)
        double length = sqrt(aa), along = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / length;
        double height2 = b[0] * b[0] + b[1] * b[1] + b[2] * b[2] - along * along;
        if (!(height2 > 1e-14 * aa)) continue;
        double height = sqrt(height2);
        double ux = ((double)uv[1].x - uv[0].x) / length, vx = ((double)uv[1].y - uv[0].y) / length;
        double uy = ((double)uv[2].x - uv[0].x - along * ux) / height, vy = ((double)uv[2].y - uv[0].y - along * vx) / height;
        // (the larger singular value of the 2 x 2 matrix)
        double p = ux * ux + uy * uy, q = vx * vx + vy * vy, r = ux * vx + uy * vy;
        double most = sqrt(0.5 * (p + q + sqrt((p - q) * (p - q) + 4.0 * r * r)));
        if (most < least) least = most;
    }
    return least < INFINITY ? (float)least : 0.0f;
}

// A hash of n bytes going on from h, eight at a time
static unsigned long long Hash(unsigned long long h, const void *data, size_t n)
{
    const unsigned char *p = data;
    unsigned long long w;
    for (; n >= 8; p += 8, n -= 8) {
        memcpy(&w, p, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static unsigned long long MeshHash(const R3D_MeshData *data)
{
    int counts[2] = { data->vertexCount, data->indexCount };
    unsigned long long h = Hash(14695981039346656037ull, counts, sizeof(counts));
    h = Hash(h, data->vertices, sizeof(R3D_Vertex) * (size_t)data->vertexCount);
    return Hash(h, data->indices, sizeof(uint32_t) * (size_t)data->indexCount);
}

// M's levels from stored data. False: not there, or of another mesh, or damaged
static bool FindStored(const R3D_MeshData *data, R3D_PreparedMesh *M, uint32_t *stored, size_t size)
{
    size_t n = size / 4, at = STORE_HEAD;
    if (n < STORE_HEAD || stored[0] != STORE_VERSION || stored[1] != R3D_LOD_VERSION) return false;
    for (uint32_t m = 0; m < stored[2]; m++) {
        if (n - at < STORE_MESH) return false;
        const uint32_t *S = &stored[at];
        uint32_t levels = S[4];
        at += STORE_MESH;
        if (levels > R3D_MESH_LEVEL_MAX || n - at < 2 * (size_t)levels) return false;
        const uint32_t *L = &stored[at];
        at += 2 * (size_t)levels;
        bool mine = S[0] == (uint32_t)M->mesh;
        if (mine && (S[1] | (unsigned long long)S[2] << 32) != M->hash) return false;
        for (uint32_t k = 0; k < levels; k++) {
            uint32_t count = L[2 * k];
            if (count > n - at) return false;
            if (!mine) { at += count; continue; }
            if (count > (uint32_t)data->indexCount || count % 3 != 0) return false;
            for (uint32_t i = 0; i < count; i++) if (stored[at + i] >= (uint32_t)data->vertexCount) return false;
            M->level[k] = (R3D_LodLevel){ .indices = &stored[at], .indexCount = (int)count };
            memcpy(&M->level[k].error, &L[2 * k + 1], 4);
            at += count;
        }
        if (!mine) continue;
        memcpy(&M->uvDensity, &S[3], 4);
        M->levels = (int)levels;
        M->stored = true;
        return true;
    }
    return false;
}

R3D_PreparedMesh R3D_PrepareMesh(const R3D_MeshData *data, int mesh, void *stored, size_t size, bool full)
{
    R3D_PreparedMesh M = { .mesh = mesh };
    if (full || stored) M.hash = MeshHash(data);
    if (stored && FindStored(data, &M, stored, size)) return M;
    Vector3 *normals = malloc(sizeof(Vector3) * (size_t)data->vertexCount);
    Vector2 *uvs = malloc(sizeof(Vector2) * (size_t)data->vertexCount);
    if (normals && uvs) {
        for (int v = 0; v < data->vertexCount; v++) {
            normals[v] = R3D_UnpackNormal(data->vertices[v].normal);
            uvs[v] = R3D_UnpackTexCoord(data->vertices[v].texcoord);
        }
        R3D_LodMesh lod = { .positions = &data->vertices[0].position.x, .positionStride = sizeof(R3D_Vertex),
                            .normals = &normals->x, .normalStride = sizeof(Vector3), .uvs = &uvs->x,
                            .uvStride = sizeof(Vector2), .vertexCount = data->vertexCount, .indices = data->indices,
                            .indexCount = data->indexCount };
        int levels = R3D_BuildLodLevels(&lod, NULL, M.level, R3D_MESH_LEVEL_MAX);
        M.levels = levels > 0 ? levels : 0;     // (an error: the mesh stays without levels)
    }
    if (full) {
        M.uvDensity = R3D_GetMeshUvDensity(data, data->indices, data->indexCount);
        for (int k = 0; k < M.levels; k++)
            if (M.level[k].indexCount > 0) M.uvDensity = fminf(M.uvDensity, R3D_GetMeshUvDensity(data, M.level[k].indices, M.level[k].indexCount));
    }
    free(normals);
    free(uvs);
    return M;
}

void R3D_UnloadPreparedMesh(R3D_PreparedMesh *mesh)
{
    if (!mesh->stored) R3D_FreeLodLevels(mesh->level, mesh->levels);
    *mesh = (R3D_PreparedMesh){ 0 };
}

void *R3D_StoreMeshes(const R3D_PreparedMesh *meshes, int count, size_t *size)
{
    size_t n = STORE_HEAD, at = STORE_HEAD;
    for (int m = 0; m < count; m++) {
        n += STORE_MESH + 2 * (size_t)meshes[m].levels;
        for (int k = 0; k < meshes[m].levels; k++) n += (size_t)meshes[m].level[k].indexCount;
    }
    uint32_t *data = malloc(4 * n);
    if (!data) return NULL;
    data[0] = STORE_VERSION;
    data[1] = R3D_LOD_VERSION;
    data[2] = (uint32_t)count;
    for (int m = 0; m < count; m++) {
        const R3D_PreparedMesh *M = &meshes[m];
        data[at] = (uint32_t)M->mesh;
        data[at + 1] = (uint32_t)M->hash;
        data[at + 2] = (uint32_t)(M->hash >> 32);
        memcpy(&data[at + 3], &M->uvDensity, 4);
        data[at + 4] = (uint32_t)M->levels;
        at += STORE_MESH;
        for (int k = 0; k < M->levels; k++, at += 2) {
            data[at] = (uint32_t)M->level[k].indexCount;
            memcpy(&data[at + 1], &M->level[k].error, 4);
        }
        for (int k = 0; k < M->levels; k++) {
            if (M->level[k].indexCount > 0) memcpy(&data[at], M->level[k].indices, 4 * (size_t)M->level[k].indexCount);
            at += (size_t)M->level[k].indexCount;
        }
    }
    *size = 4 * n;
    return data;
}
