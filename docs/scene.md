# Drawing a large scene of boxes and models

What a program needs to draw a large, mostly static scene quickly: which faces, draws, levels and textures are worth drawing from where the camera is, and which shadows can be kept. The caller owns the scene and describes it with plain arrays and callbacks; nothing here reads files. Each header documents its own calls.

## Describing the scene

`R3D_BoxList` (`r3d_box_volumes.h`) is the boxes: bounds, turned boxes, the material of each, and per material whether its boxes are merged into meshes and whether they hide what is behind them. Arrays may be fields of the caller's records (strides). `R3D_BoxLookFn` says how a material is drawn, asked at every draw, so the caller can swap shaders.

## The parts

| Header | What it does |
|---|---|
| `r3d_cells.h` | Sorts boxes and instances into cells, one draw each; joins small ones |
| `r3d_box_faces.h` | Finds the faces that other boxes cover, again only near a change |
| `r3d_box_mesh.h` | One mesh of the visible faces of a cell's boxes; instance buffers; a callback can write a key into the vertices |
| `r3d_scene_draw.h` | Draws ranges of boxes and models: those in view now, the rest only when a shadow map needs them (`R3D_DRAW_SEEN`, `R3D_DRAW_LATE`) |
| `r3d_box_levels.h` | Coarser levels of the boxes for far away, chosen per node with hysteresis |
| `r3d_lod.h` | Coarser levels of a model's meshes ([lod.md](lod.md)) |
| `r3d_box_occluders.h` | Leaves out draws that stand behind large boxes, while that pays ([occlusion.md](occlusion.md)) |
| `r3d_box_stream.h` | Builds the full meshes only near the camera; farther out the levels stand in |
| `r3d_texture_streamer.h` | Loads only the texture levels that can be seen, on a worker thread ([texture_stream.md](texture_stream.md)) |
| `r3d_loose_boxes.h` | Boxes that move or are being edited: instanced cubes with a pose each |
| `r3d_box_cut.h` | Takes boxes out of the static draws for that, and puts them back |
| `r3d_box_volumes.h` | The occlusion and sky-visibility volumes, baked from the boxes |
| `r3d_sun_shadow.h`, `r3d_sun_cache.h` | The sun's shadow maps, drawn once and kept: tiles fixed in the world per cascade, a far map, overlays for what moves |
| `r3d_probe_set.h` | Takes and shows the pictures of reflection probes, the nearest first |
| `r3d_quality.h` | Quality levels for all of it |

## A frame

1. `R3D_UpdateProbeSet`, outside of `R3D_Begin`.
2. `R3D_Begin`, then `R3D_PushSunShadows` and the other lights, `R3D_PushProbeSet`.
3. `R3D_SelectBoxLevels`, `R3D_UpdateBoxStream`, `R3D_BeginBoxOccluders`.
4. `R3D_DrawBoxScene` and `R3D_DrawModelRange` with an `R3D_DrawPass`, `R3D_DrawLooseBoxes`.
5. `R3D_End`.

## After a change

Tell each cache where the change was, as world boxes, instead of clearing it: `R3D_CarrySunShadows` (or `R3D_TouchSunShadows`), `R3D_UpdateBoxOcclusion`, `R3D_FindHiddenFacesOf`. A count of -1 means everywhere. Caches are stamped with the caller's version number; `from` and `to` move the stamp on.

Two versions of a scene that take turns each keep an `R3D_SunState` (`R3D_SaveSunState`, `R3D_UseSunState`).
