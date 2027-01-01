# Render paths

`R3D_SetRenderPath()` chooses how a frame's opaque surfaces are lit. The deferred path is the default and draws everything. The forward path is for phones: their GPUs draw in tiles, and every pass over the whole picture (G-buffer, lights, ambient, fog) costs them memory traffic. It lights a surface while it is drawn and needs no G-buffer.

Status: written, off by default. No quality preset uses it yet.

## Order of a forward frame

`R3D_End()` branches once, after the shadow maps, culling and sorting. The path is that of the last `R3D_Begin()`. The frame's environment is a copy with the effects below switched off, so the passes that both paths share need no cases.

1. Shadow maps, as in the deferred path.
2. One render pass into one HDR colour target and the depth buffer: opaque lit surfaces (front to back, no depth pre-pass), opaque unlit ones, the sky, blended surfaces. Distance fog is part of each surface's shader and of the sky's.
3. Only with fog banks: the depth buffer is copied to `R3D_TARGET_DEPTH` as view depths before the blended surfaces, the banks are marched and laid over the scene, then the blended surfaces are drawn. This splits the render pass.
4. Screen shaders: the depth is copied the same way when one of them reads it (its code names a depth or position function). Without a reader the depth is dropped with the tiles (`glInvalidateFramebuffer`), unless `R3D_SetOutputDepth` keeps it; the output's depth is then the far plane.
5. Auto exposure, tonemapping, FXAA / SMAA, output: the existing passes.

No G-buffer target is allocated by such a frame.

## What it draws

| Effect | Forward path |
|---|---|
| Sun with its shadow map | yes, 4 taps; of a cascaded sun only the widest map, no far map, so near the camera its shadow is coarser and leaks further through thin walls than deferred's. A second directional light: no |
| Lamps | yes, up to 16 to a cell of 4 m, strongest first; they fade out between 52 and 60 m from the camera (up and down: 20 and 28 m) |
| Lamp shadows | the strongest shadowed lamp at a point; where two are about as strong, neither |
| Clip boxes and `fill` of lamps | yes |
| Ambient colour, irradiance, sky visibility | yes; sky visibility the same as deferred's: around thin walls (8 lookups) where the volume has edge words, trilinear (1 lookup) where it has none |
| Ambient map reflections | no; the irradiance stands in for them, so metal has a flat colour |
| Normal, ORM, emission maps; cutout; fade; two-sided; skinning; instances | yes |
| Blended surfaces | yes, by the same shader as opaque ones |
| Distance fog, fog banks | yes |
| Screen shaders | yes, except those that read normals |
| SSAO, SSIL, SSGI, SSR, volumetric fog, depth of field, bloom, decals, probes, baked world occlusion, the views of single buffers | no; the log says so once per effect asked for |
| Probe captures | drawn by the deferred path |

## Lamps

A limit per draw is not enough: in five of nine maps between 24 and 78 % of the visible draws touch more than 4 lamps, because merged meshes are large. So the lamps are looked up by place:

- a grid of 32 x 16 x 32 cells of 4 m in the **world** around the camera, filled on the CPU, each cell with the up to 16 strongest lamps that reach it (`CELL_LAMPS`, `LIT_CELL_LAMPS`). World cells and not screen tiles, so that a lamp left out doesn't come and go when the camera only turns;
- the grid moves with the camera in whole cells, and is filled again only when it moved or a lamp changed;
- the shader reads its cell once per pixel: one texel of an `RGBA32UI` 3D texture with 8 lamp numbers, and one of an `RG32UI` texture with their corners (below). Only a cell with more than 8 lamps has a second texel of each; a bit in the first says so. The code for the second texel, and that for the corners, is only in the programs of a run in which a cell has needed it (`LIT_LAMP_MORE`, `LIT_LAMP_FADES`): on Mali code that never runs costs time too. Once needed it stays, so a moving camera compiles at most once more for each. Then the shader reads the lamps' data from an `RGBA32F` texture that grows with the number of lamps;
- a lamp that loses its place in a neighbouring cell would leave an edge there. So each cell has 8 bits per lamp, one per corner, 0 where a cell around that corner leaves the lamp out, and the shader mixes them over the cell: the lamp is gone where the cell without it begins, and whole where no cell around leaves it out. (Fading by strength instead, towards that of the first lamp left out, darkened crowded places: a bright small lamp in a cell put the limit above everything else.) Lamps are ranked by their strength in the middle of the cell. The fade takes up to the whole 4 m of the neighbouring cell, so with a low limit it costs more light than the lamps left out: with 8 lamps to a cell a street full of neon (`neon_district`, 181 lamps) had more than a tenth of its pixels darker than in the deferred path in 10 of 60 views, most of it by the fade. With 16 no view has. Fading only near the border keeps the light, but shows a hard edge on the floor;
- lamps out of view count too (`R3D_MOD_LIGHT.listLamps`), so a cell's choice doesn't change when the camera turns;
- past the grid's edge a surface gets no lamps: they fade out before it, by the distance from the camera.

What is still lost against the deferred path: the lamps past that distance (seen from high above a street), the lamps of a cell with more than 16, and all lamp shadows at a point but one.

The code is `src/modules/r3d_lampgrid.c`.

Measured with the prototype (Mali-G52, 960 x 432, up to 8 lamps, 3 interleaved rounds; % of the deferred `potato` frame): the grid 55 % in `tests/phone` and 57 % in `pine_forest`, a list of lamps per draw 58 % and 60 %. The same picture (`pine_forest`: rounding level). A refill takes 0.5 to 0.8 ms on the phone's CPU with 5 or 6 lamps; with hundreds it is not measured.

Bounds: `mesh.instance.aabb` is in model space, and instanced draws have only their cluster's box. Whatever is tested against lamps must be in world space.

## Shader

A file of its own, `shaders/scene/lit.frag`, not a variant of `forward.frag`. Loaded per surface shader on first use; without an alpha test for solid materials.

- At most 16 samplers, those of a package's surface shader included, on every GPU: 5 for the maps and the irradiance, 1 for the sun, 3 for the lamps, 1 for the sky visibility (with or without edge words), 1 for spot shadows, 1 for each size of point shadow map in use (up to 4), 2 for fog banks. Where a material's own don't fit, `lit_features_fit` leaves out shadows of point lights, the smallest maps first, then those of spot lights.
- Lamps as flat `vec4`s: no struct copied out of a block (Adreno), no function that returns a light (Mali).
- After the surface shader's code no short names: packages define macros such as `V` or `F`. The shader's own code goes above it, or uses names with a prefix.
- What a frame can have switched off is a program without it, not a branch: `r3d_shader_use_lit()` finds or builds the program for a set of features.

## Measured

Mali-G52 MC2 (realme RMX3710), view 1 of each map, the running app, mean of 3 interleaved runs of 4 s, phone at 33.5 C at the start of each map's set (2027-01-01). Frame time (frames a second):

| Map | deferred `potato`, 960 x 432 | forward, 960 x 432 | deferred `low`, 1200 x 540 | forward, 1200 x 540 |
|---|---|---|---|---|
| `tests/phone` | 33.9 ms (29.5) | 27.7 ms (36.1) | 44.2 ms (22.6) | 34.1 ms (29.3) |
| `pine_forest` | 29.4 ms (34.0) | 16.6 ms (60, the display's limit) | 41.0 ms (24.4) | 23.8 ms (42.1) |
| `monolith` | 39.4 ms (25.4) | 22.5 ms (44.4) | 52.8 ms (18.9) | 30.8 ms (32.5) |

The worst place, many lamps (`neon_district`, view 2, 960 x 432): deferred 107 ms, forward with 8 lamps to a cell 66 ms, with 16 lamps 92 ms.

Judge by the running app: frames timed one by one with `glFinish` gave much smaller gains and jumped between two levels (probably the GPU's clock).

Tried and left out, the picture unchanged:

- a program per draw without lamps, or without lamp shadows, where none reaches the draw's box: 1.1 ms in `pine_forest`, 0.3 ms in `tests/phone`, but about twice the programs in most maps, each a stall when it is compiled (on a desktop 11 frames of 85 to 180 ms in `neon_district`). At the 16-lamp place above it, with the next one, gave 10 ms: worth another look for maps full of lamps, with the programs compiled while loading;
- a cheaper lamp shadow (packed data, no basis matrix, lamps before the ambient light): 1.1 ms faster in `tests/phone`, 2 ms slower in `pine_forest`.

What costs most now are the lamp shadows: without them a frame was 5 to 7 ms shorter at 1200 x 540 (measured before the last change).
