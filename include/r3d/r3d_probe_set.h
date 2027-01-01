/* r3d_probe_set.h -- R3D Probe Set
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// A scene's reflection probes (R3D_ProbeBox): takes their pictures a side a frame, the nearest probe first, again when
// the scene changes, keeps the nearest ones' in memory, and shows those that count from where the camera is.
#ifndef R3D_PROBE_SET_H
#define R3D_PROBE_SET_H

#include "./r3d_probe.h"

#define R3D_PROBES_ACTIVE   16          // most the renderer takes at once
#define R3D_PROBES_KEPT     32          // most pictures in video memory (about 4 MB each): the nearest probes'

// A probe's box: `position` is the middle of its floor; eye: where the picture is taken, from there in the box's own frame
typedef struct {
    Vector3 position, size, eye;
    Quaternion rotation;
    float fade;
    bool gone;                          // not in the scene now
} R3D_ProbePlace;

// What pictures show: another key means they are out of date. look: whatever changes how the scene looks but isn't in it
typedef struct { unsigned int version, look; } R3D_ProbeKey;

typedef struct {
    R3D_ProbePlace (*place)(void *ctx, int i);
    float (*ray)(void *ctx, Vector3 from, Vector3 dir, float far);      // distance to what a ray meets; `far`: nothing
    void (*begin)(void *ctx, Camera3D camera);      // before a side's frame begins (clip planes)
    void (*draw)(void *ctx, Camera3D camera);       // the scene, in it: all that stands still
    void (*end)(void *ctx);
    void *ctx;
} R3D_ProbeCalls;

typedef struct {
    uint32_t handle;                    // 0: no place for a picture
    bool taken;                         // has a picture (maybe an old one)
    R3D_ProbeKey key;                   // what it was taken of
    float shown;                        // 0 .. 1, the fade in
    BoundingBox walls;                  // from the box's middle along its axes
} R3D_ProbeState;

// Start with { .taking = -1 }
typedef struct {
    R3D_ProbeState *probes;
    int count;
    int taking, face;                   // the probe being taken (-1: none) and its next side
    unsigned int generation;            // changes whenever what the probes show does
    double time;                        // of the last update, for the fade in
} R3D_ProbeSet;

#ifdef __cplusplus
extern "C" {
#endif

// Needs the GL context when it holds probes
R3DAPI void R3D_UnloadProbeSet(R3D_ProbeSet *set);

// Once a frame, outside of R3D_Begin: takes the next side that is needed (settle: everything that counts, now). *taken:
// pictures finished. How many probes wait for a picture or still fade in
R3DAPI int R3D_UpdateProbeSet(R3D_ProbeSet *set, const R3D_ProbeCalls *calls, int count, R3D_ProbeKey key, Vector3 eye, bool settle,
                              int *taken);

// The probes that count in this frame. Which ones depends on where the eye is, not on where it looks: the nearest
// R3D_PROBES_ACTIVE, the last of them fading out before another takes its place
R3DAPI void R3D_PushProbeSet(const R3D_ProbeSet *set, const R3D_ProbeCalls *calls, Vector3 eye);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
