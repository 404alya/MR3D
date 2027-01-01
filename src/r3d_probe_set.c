/* r3d_probe_set.c -- R3D Probe Set
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

#include <r3d/r3d_probe_set.h>
#include <r3d/r3d_core.h>
#include <r3d/r3d_draw.h>
#include <r3d/r3d_environment.h>
#include <raymath.h>
#include <math.h>
#include <stdlib.h>

#define PROBE_FACE      256         // px, one side of a picture
#define PROBE_FADE_IN   0.25f       // s, after the first picture

static bool SameKey(R3D_ProbeKey a, R3D_ProbeKey b) { return a.version == b.version && a.look == b.look; }

static void Drop(R3D_ProbeSet *S)
{
    for (int i = 0; i < S->count; i++) R3D_UnloadProbeBoxes(&S->probes[i].handle, 1);
    S->count = 0;
    S->taking = -1;
}

void R3D_UnloadProbeSet(R3D_ProbeSet *S)
{
    unsigned int generation = S->generation;
    Drop(S);
    free(S->probes);
    *S = (R3D_ProbeSet){ .taking = -1, .generation = generation };
}

// A picture reserved per probe, at most R3D_PROBES_KEPT (Farthest then says whose goes). The same number of probes keeps
// the old pictures until their successors are there
static void ReservePictures(R3D_ProbeSet *S, int count)
{
    if (S->count == count) return;
    Drop(S);
    S->generation++;
    if (count == 0) return;
    uint32_t handles[R3D_PROBES_KEPT] = { 0 };
    int kept = count < R3D_PROBES_KEPT ? count : R3D_PROBES_KEPT;
    R3D_ProbeState *more = realloc(S->probes, sizeof(R3D_ProbeState) * (size_t)count);
    if (!more) return;
    S->probes = more;
    if (!R3D_LoadProbeBoxes(handles, kept, PROBE_FACE)) return;
    for (int i = 0; i < count; i++) S->probes[i] = (R3D_ProbeState){ .handle = i < kept ? handles[i] : 0 };
    S->count = count;
}

static Vector3 ProbeEye(const R3D_ProbePlace *b)
{
    return Vector3Add(b->position, Vector3RotateByQuaternion(b->eye, b->rotation));
}

// Where a probe's walls are, from its box's middle along the box's axes: the box's sides, but where most rays from
// the eye through a side meet nothing there, the side is open (the end of a box in the middle of a street) and the
// wall is what they do meet farther out. Without it a reflection would show what is behind an open side too near
static BoundingBox ProbeWalls(const R3D_ProbeCalls *calls, const R3D_ProbePlace *b)
{
    enum { RAYS = 5 };
    const float far = 2000.0f;
    // (arrays, to go by the axis: an index past a Vector3's x reads something else in a WebAssembly build)
    float3 half = Vector3ToFloatV(Vector3Scale(b->size, 0.5f));
    float3 eye = Vector3ToFloatV(Vector3Subtract(b->eye, (Vector3){ 0.0f, half.v[1], 0.0f }));
    float3 walls[2] = { { { -half.v[0], -half.v[1], -half.v[2] } }, half };     // toward - and +
    for (int side = 0; side < 6; side++) {
        int a = side / 2, u = (a + 1) % 3, v = (a + 2) % 3;
        float sign = side % 2 ? -1.0f : 1.0f;
        float at[RAYS * RAYS];
        for (int k = 0; k < RAYS * RAYS; k++) {
            float3 to;
            to.v[a] = sign * half.v[a];
            to.v[u] = half.v[u] * 0.8f * ((float)(k % RAYS) / (RAYS - 1) * 2.0f - 1.0f);
            to.v[v] = half.v[v] * 0.8f * ((float)(k / RAYS) / (RAYS - 1) * 2.0f - 1.0f);
            Vector3 dir = Vector3Normalize((Vector3){ to.v[0] - eye.v[0], to.v[1] - eye.v[1], to.v[2] - eye.v[2] });
            float dist = calls->ray(calls->ctx, ProbeEye(b), Vector3RotateByQuaternion(dir, b->rotation), far);
            float d = dist >= far ? far : fabsf(eye.v[a] + Vector3ToFloatV(dir).v[a] * dist);
            int i = k;                                  // (sorted as they come: the median counts)
            for (; i > 0 && at[i - 1] > d; i--) at[i] = at[i - 1];
            at[i] = d;
        }
        walls[side % 2 ? 0 : 1].v[a] = sign * fmaxf(at[RAYS * RAYS / 2], half.v[a]);
    }
    return (BoundingBox){ { walls[0].v[0], walls[0].v[1], walls[0].v[2] }, { walls[1].v[0], walls[1].v[1], walls[1].v[2] } };
}

// How far a point is outside a probe's box (0: inside)
static float ProbeDistance(const R3D_ProbePlace *b, Vector3 at)
{
    Vector3 q = Vector3RotateByQuaternion(Vector3Subtract(at, b->position), QuaternionInvert(b->rotation));
    Vector3 in = { Clamp(q.x, -0.5f * b->size.x, 0.5f * b->size.x), Clamp(q.y, 0.0f, b->size.y),
                   Clamp(q.z, -0.5f * b->size.z, 0.5f * b->size.z) };
    return Vector3Distance(q, in);
}

// How little a probe matters from a place: how far it is, in box sizes. A small box is only worth its picture
// nearby; the large one of a street is still in view from afar
static float ProbeRank(const R3D_ProbePlace *b, Vector3 at)
{
    return ProbeDistance(b, at) / Vector3Length(b->size);
}

// One side of a probe's picture: a frame of the scene from its eye. Without the effects that only know what is on the
// screen: they would show the borders between the sides
static void TakeFace(const R3D_ProbeCalls *calls, uint32_t handle, Vector3 eye, int face)
{
    R3D_Environment *env = R3D_GetEnvironment();
    bool ssao = env->ssao.enabled, ssil = env->ssil.enabled, ssgi = env->ssgi.enabled, ssr = env->ssr.enabled;
    env->ssao.enabled = env->ssil.enabled = env->ssgi.enabled = env->ssr.enabled = false;
    Camera3D camera = R3D_GetProbeFaceCamera(eye, face);
    calls->begin(calls->ctx, camera);
    R3D_BeginProbeFace(handle, face, R3D_CameraFromRL(camera));
        calls->draw(calls->ctx, camera);
    R3D_End();
    calls->end(calls->ctx);
    env->ssao.enabled = ssao;
    env->ssil.enabled = ssil;
    env->ssgi.enabled = ssgi;
    env->ssr.enabled = ssr;
}

// The probe with a picture's place that matters least from the eye, *dist its ProbeRank; -1 when every probe has one
static int Farthest(const R3D_ProbeSet *S, const R3D_ProbeCalls *calls, Vector3 eye, float *dist)
{
    int from = -1;
    *dist = 0.0f;
    if (S->count <= R3D_PROBES_KEPT) return -1;
    for (int i = 0; i < S->count; i++) {
        if (S->probes[i].handle == 0) continue;
        R3D_ProbePlace place = calls->place(calls->ctx, i);
        float at = place.gone ? INFINITY : ProbeRank(&place, eye);
        if (from >= 0 && at <= *dist) continue;
        *dist = at;
        from = i;
    }
    return from;
}

int R3D_UpdateProbeSet(R3D_ProbeSet *S, const R3D_ProbeCalls *calls, int count, R3D_ProbeKey key, Vector3 eye, bool settle, int *taken)
{
    *taken = 0;
    if (count == 0 && S->count == 0) return 0;
    ReservePictures(S, count);

    double now = GetTime();
    float step = S->time > 0.0 ? (float)(now - S->time) : 0.0f;
    S->time = now;
    for (int i = 0; i < S->count; i++) {
        R3D_ProbeState *b = &S->probes[i];
        if (!b->taken || b->shown >= 1.0f) continue;
        b->shown = settle ? 1.0f : fminf(1.0f, b->shown + step / PROBE_FADE_IN);
        S->generation++;
    }

    int waiting, done = 0;
    do {
        // The nearest one that needs a picture, unless one is half done
        waiting = 0;
        int next = -1;
        float nearest = INFINITY, farthest;
        int from = Farthest(S, calls, eye, &farthest);
        for (int i = 0; i < S->count; i++) {
            R3D_ProbePlace place = calls->place(calls->ctx, i);
            if (place.gone || (S->probes[i].taken && SameKey(S->probes[i].key, key))) continue;
            float dist = ProbeRank(&place, eye);
            // (without a place: only in that of one clearly farther away, or two alike would take turns)
            if (S->probes[i].handle == 0 && dist * 1.1f + 0.1f >= farthest) continue;
            waiting++;
            if (dist < nearest) {
                nearest = dist;
                next = i;
            }
        }
        if (next < 0) break;
        if (S->taking < 0 || S->taking >= S->count || !SameKey(S->probes[S->taking].key, key)) {
            if (S->probes[next].handle == 0) {
                S->probes[next].handle = S->probes[from].handle;
                S->probes[from] = (R3D_ProbeState){ 0 };
            }
            R3D_ProbePlace place = calls->place(calls->ctx, next);
            S->taking = next;
            S->face = 0;
            S->probes[next].key = key;
            S->probes[next].walls = ProbeWalls(calls, &place);
        }
        int i = S->taking;
        R3D_ProbePlace place = calls->place(calls->ctx, i);
        do TakeFace(calls, S->probes[i].handle, ProbeEye(&place), S->face++); while (settle && S->face < 6);
        if (S->face >= 6) {
            if (settle) S->probes[i].shown = 1.0f;
            S->probes[i].taken = true;
            S->taking = -1;
            S->generation++;
            waiting--;
            done++;
        }
    } while (settle && waiting > 0 && done < R3D_PROBES_ACTIVE);    // (no more than count at once; the rest follow frame by frame)
    for (int i = 0; i < S->count; i++) waiting += S->probes[i].taken && S->probes[i].shown < 1.0f;
    *taken = done;
    return waiting;
}

void R3D_PushProbeSet(const R3D_ProbeSet *S, const R3D_ProbeCalls *calls, Vector3 eye)
{
    if (S->count == 0) return;
    int near[R3D_PROBES_ACTIVE], n = 0;      // sorted by distance
    float dist[R3D_PROBES_ACTIVE], next = INFINITY;
    for (int i = 0; i < S->count; i++) {
        R3D_ProbePlace place = calls->place(calls->ctx, i);
        if (place.gone || !S->probes[i].taken || S->probes[i].shown <= 0.0f) continue;
        float at = ProbeRank(&place, eye);
        if (n == R3D_PROBES_ACTIVE && at >= dist[n - 1]) {
            next = fminf(next, at);
            continue;
        }
        if (n == R3D_PROBES_ACTIVE) next = fminf(next, dist[--n]);
        int k = n++;
        for (; k > 0 && dist[k - 1] > at; k--) {
            dist[k] = dist[k - 1];
            near[k] = near[k - 1];
        }
        dist[k] = at;
        near[k] = i;
    }
    // The smallest box first: it covers the larger ones around it (of equal ones the first in the map)
    int order[R3D_PROBES_ACTIVE];
    for (int k = 0; k < n; k++) {
        int j = k;
        for (; j > 0; j--) {
            R3D_ProbePlace a = calls->place(calls->ctx, near[order[j - 1]]), b = calls->place(calls->ctx, near[k]);
            float va = a.size.x * a.size.y * a.size.z, vb = b.size.x * b.size.y * b.size.z;
            if (va < vb || (va == vb && near[order[j - 1]] < near[k])) break;
            order[j] = order[j - 1];
        }
        order[j] = k;
    }
    R3D_ProbeBox boxes[R3D_PROBES_ACTIVE];
    for (int o = 0; o < n; o++) {
        int k = order[o];
        R3D_ProbePlace b = calls->place(calls->ctx, near[k]);
        boxes[o] = (R3D_ProbeBox){
            .handle = S->probes[near[k]].handle, .eye = ProbeEye(&b), .rotation = b.rotation, .size = b.size, .fade = b.fade,
            .walls = S->probes[near[k]].walls,
            .center = Vector3Add(b.position, Vector3RotateByQuaternion((Vector3){ 0.0f, 0.5f * b.size.y, 0.0f }, b.rotation)),
            .strength = S->probes[near[k]].shown * (isfinite(next) && next > 0.0f ? Clamp((next - dist[k]) / (0.25f * next), 0.0f, 1.0f) : 1.0f),
        };
    }
    R3D_PushProbeBoxes(boxes, n);
}
