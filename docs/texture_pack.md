# r3d_texture_pack

`include/r3d/r3d_texture_pack.h`, `src/r3d_texture_pack.c`: a file with a scene's textures as the graphics card stores them (BC7, every mip level), so that a load reads and uploads them instead of unpacking and compressing images. It also holds other prepared data, such as the simplified levels of models (`r3d_prepared_mesh.h`, below). Plain C11 on libc and the system's file calls (`pread`, on Windows `ReadFile`): no raylib, no OpenGL, no global state.

What the entries are called, where the file is and when an entry is out of date is up to the program: the pack only stores the size, hash and stamp of the sources it is given. [Texture streaming](texture_stream.md) reads single levels from an open pack.

## API

| Call | Does |
|---|---|
| `R3D_OpenTexturePack(pack, path)` | Opens a pack and checks its header and all of its index. NULL: open; else what is wrong, a constant text (`*pack` is then `{ 0 }`). The file stays open |
| `R3D_CloseTexturePack(pack)` | Closes it (`{ 0 }` afterwards) |
| `R3D_FindTexturePackEntry(pack, key, isColor)` | The entry's index, -1: none. One key can be there twice, as colour (sRGB) and as data |
| `pack->entries[i]` | `R3D_TexturePackEntry`: key, colour, solid, width, height, levels, the image's pixel format, size, hash and stamp of its sources, `dataSize` (above 0: no texture but that many bytes), `offset[level]` in the file (level 0 is the largest) |
| `R3D_GetTexturePackLevelSize(w, h, level)`, `R3D_GetTexturePackRangeSize(e, first, last)` | Bytes of one level, and of the levels `first` .. `last` |
| `R3D_ReadTexturePackLevels(pack, entry, first, last, out)` | Reads these levels with one read, from any thread. Level *l* begins at `offset[l] - offset[last]` in `out` |
| `R3D_ReadTexturePackData(pack, entry, out)` | Reads a data entry, `dataSize` bytes, from any thread |
| `R3D_BeginTexturePack`, `R3D_IsInTexturePack`, `R3D_AddTexturePackLevels`, `R3D_AddTexturePackData`, `R3D_EndTexturePack` | The writer. It writes `<path>.partial` and renames it at the end, so an older pack is replaced as a whole or not at all |
| `R3D_LoadTextureFromPack(pack, entry, first, data, wrap, filter)` | `r3d_texture.h`: a texture from the levels another thread may have read |
| `R3D_AddTextureToPack(writer, entry, texture)` | `r3d_texture.h`: a BC7 texture read back from the graphics card into the pack |

## The file

Little-endian; a machine of the other byte order refuses it.

| Part | Content |
|---|---|
| header, 64 bytes | magic `MSTEXPK\n`, u32 version (`R3D_TEXTURE_PACK_VERSION`), u32 byte-order tag `0x01020304`, u64 file size, u64 where the index begins, u32 texture count, 20 bytes 0, u64 hash |
| content | per texture its levels in one piece, the **smallest first**, on a multiple of 16 bytes. The small levels are one read; each larger one is the next piece. A data entry's bytes begin on a multiple of 16 too |
| index | per texture: u32 key length, u32 flags (1 colour, 2 solid, 4 data), u32 width, height, levels, format, u64 source size, u64 source hash, u64 source stamp, u64 offset per level (data: u64 offset, u64 size, and all fields of a texture 0), the key with its NUL, filled up with 0 to a multiple of 8 |

- **The hash** is FNV-1a 64 of the header before it and of the index. The levels aren't covered: any bytes are a picture, and reading them all to check them would cost what the pack saves.
- **A level's size isn't stored:** it follows from the texture's size, and the reader checks that the offsets agree with it.
- **Checked before use:** file size, version, places, counts, sizes (at most 32768 px), level counts, flags, names, each key once.
- **A change of the format** raises `R3D_TEXTURE_PACK_VERSION`. Version 1 (no data entries, no stamps) is still read; a pack newer than the program is refused, and the program loads its images.

## Prepared meshes

`include/r3d/r3d_prepared_mesh.h`, `src/r3d_prepared_mesh.c`: what a mesh needs besides its triangles, made or taken from data stored earlier. No OpenGL; any thread may prepare any mesh.

| Call | Does |
|---|---|
| `R3D_PrepareMesh(data, mesh, stored, size, full)` | The mesh's simplified levels ([lod.md](lod.md)) and how dense its texture coordinates are: from stored data, or anew when that is of another mesh, of another version or damaged |
| `R3D_UnloadPreparedMesh(mesh)` | Frees it. Levels from stored data point into that data, which has to stay as long as they are used |
| `R3D_StoreMeshes(meshes, count, &size)` | All prepared meshes of a model as one block of data, for `R3D_AddTexturePackData` |
| `R3D_GetMeshUvDensity(data, indices, count)` | How little the texture coordinates change per metre, for texture streaming |

Each stored mesh has the hash of the vertices and indices it was made from, so levels are never used for another mesh, whichever file the change was in. The versions of the data (`STORE_VERSION`) and of the simplifier (`R3D_LOD_VERSION`) are stored too.

## Notes

- **Texture names:** R3D sorts draws by their textures' OpenGL names, and the order decides which of two surfaces at the same depth is seen. `R3D_LoadTextureBC7` therefore takes and frees names as a compressing load does; without that, a few hundred pixels at such edges differed. The textures of one model file are uploaded in the order the worker threads finish them, or, from a pack, in the file's order: there names can differ, as they can between two loads without a pack.

## Test

Monolith's `./build.sh test texpack` (`tests/unit/texpack_test.c`): packs and stored meshes written, read, cut off, changed byte by byte, and of older versions.
