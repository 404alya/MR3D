/* r3d_texture_pack.c -- R3D Texture Pack
 *
 * Copyright (c) 2026 the monolith authors
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * For conditions of distribution and use, see accompanying LICENSE file.
 */

// See r3d_texture_pack.h
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L     // pread, fstat
#endif

#include <r3d/r3d_texture_pack.h>

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define MAGIC           "MSTEXPK\n"
#define BYTE_ORDER_TAG  0x01020304u
#define HEADER_SIZE     64
#define HASHED_SIZE     56          // of the header
#define RECORD_SIZE     48          // of an index record, without its offsets and key (version 1: 40, no source stamp)
#define SIDE_MAX        32768
#define FLAG_COLOR      1u
#define FLAG_SOLID      2u
#define FLAG_DATA       4u          // no texture: its "offsets" are two, where it is and its size
#define FNV_START       14695981039346656037ULL

static uint64_t Hash(uint64_t h, const void *data, size_t size)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < size; i++) h = (h ^ p[i]) * 1099511628211ULL;
    return h;
}

static uint32_t Get32(const char *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t Get64(const char *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static int Side(int size, int level) { return size >> level > 1 ? size >> level : 1; }

// The levels down to 1 x 1
static int FullLevels(int width, int height)
{
    int n = 1;
    for (int side = width > height ? width : height; side > 1; side >>= 1) n++;
    return n;
}

size_t R3D_GetTexturePackLevelSize(int width, int height, int level)
{
    size_t w = (size_t)Side(width, level), h = (size_t)Side(height, level);
    return (w + 3) / 4 * ((h + 3) / 4) * 16;
}

size_t R3D_GetTexturePackRangeSize(const R3D_TexturePackEntry *e, int first, int last)
{
    size_t size = 0;
    for (int l = first; l <= last; l++) size += R3D_GetTexturePackLevelSize(e->width, e->height, l);
    return size;
}

// #region The file: open, read at a place from any thread, close

#ifdef _WIN32
static void *FileOpen(const char *path, uint64_t *size)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER s;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (!GetFileSizeEx(h, &s)) { CloseHandle(h); return NULL; }
    *size = (uint64_t)s.QuadPart;
    return h;
}

static void FileClose(void *file) { CloseHandle(file); }

static bool FileRead(void *file, uint64_t at, void *out, size_t size)
{
    for (char *p = out; size > 0; ) {
        OVERLAPPED place = { .Offset = (DWORD)at, .OffsetHigh = (DWORD)(at >> 32) };
        DWORD got = 0, want = size < 0x40000000 ? (DWORD)size : 0x40000000;
        if (!ReadFile(file, p, want, &got, &place) || got == 0) return false;
        p += got;
        at += got;
        size -= got;
    }
    return true;
}
#else
static void *FileOpen(const char *path, uint64_t *size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return NULL;
    int *file = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? malloc(sizeof(int)) : NULL;
    if (!file) { close(fd); return NULL; }
    *file = fd;
    *size = (uint64_t)st.st_size;
    return file;
}

static void FileClose(void *file)
{
    close(*(int *)file);
    free(file);
}

static bool FileRead(void *file, uint64_t at, void *out, size_t size)
{
    for (char *p = out; size > 0; ) {
        ssize_t got = pread(*(int *)file, p, size, (off_t)at);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        p += got;
        at += (uint64_t)got;
        size -= (size_t)got;
    }
    return true;
}
#endif

// #endregion

// #region Reader

static int CompareEntries(const R3D_TexturePackEntry *a, const R3D_TexturePackEntry *b)
{
    int c = strcmp(a->key, b->key);
    return c ? c : (int)a->isColor - (int)b->isColor;
}

// Sorts order[0 .. n) by key (a merge sort: qsort has no place for the entries)
static void SortOrder(const R3D_TexturePackEntry *entries, int *order, int *scratch, int n)
{
    if (n < 2) return;
    int half = n / 2;
    SortOrder(entries, order, scratch, half);
    SortOrder(entries, order + half, scratch, n - half);
    memcpy(scratch, order, sizeof(int) * (size_t)half);
    for (int a = 0, b = half, o = 0; a < half; )
        order[o++] = b < n && CompareEntries(&entries[order[b]], &entries[scratch[a]]) < 0 ? order[b++] : scratch[a++];
}

// Where a data entry is: its two numbers at p into *e
static const char *ReadDataPlace(R3D_TexturePackEntry *e, const char *p, uint64_t indexAt)
{
    uint64_t place = Get64(p), size = Get64(p + 8);
    if (place < HEADER_SIZE || place % 16 != 0 || place > indexAt || size < 1 || size > indexAt - place || size > SIZE_MAX / 2)
        return "an entry's data is outside the file";
    e->offset[0] = place;
    e->dataSize = (size_t)size;
    return NULL;
}

// The index records into pack->entries. indexAt: where the index begins, which is where the levels end
static const char *ReadIndex(R3D_TexturePack *pack, uint32_t version, uint64_t indexAt, size_t indexSize)
{
    size_t at = 0, recordSize = version >= 2 ? RECORD_SIZE : 40;
    for (int i = 0; i < pack->count; i++) {
        R3D_TexturePackEntry *e = &pack->entries[i];
        if (indexSize - at < recordSize) return "its index is cut off";
        const char *p = pack->index + at;
        uint32_t keyLen = Get32(p), flags = Get32(p + 4), width = Get32(p + 8), height = Get32(p + 12), levels = Get32(p + 16);
        uint32_t format = Get32(p + 20);
        at += recordSize;
        bool data = version >= 2 && flags == FLAG_DATA;
        if (data && (width || height || levels || format)) return "an entry's data has the fields of a texture";
        if (!data && (width < 1 || height < 1 || width > SIDE_MAX || height > SIDE_MAX)) return "a texture's size is out of range";
        if (!data && (levels < 1 || levels > (uint32_t)FullLevels((int)width, (int)height))) return "a texture's level count is out of range";
        if (!data && (flags & ~(FLAG_COLOR | FLAG_SOLID))) return "a texture has an unknown flag";
        if (format > INT_MAX) return "a texture's format is out of range";
        *e = (R3D_TexturePackEntry){ .isColor = flags & FLAG_COLOR, .solid = flags & FLAG_SOLID, .width = (int)width, .height = (int)height,
                         .levels = (int)levels, .format = (int)format, .sourceSize = Get64(p + 24), .sourceHash = Get64(p + 32),
                         .sourceStamp = version >= 2 ? Get64(p + 40) : 0 };

        // The levels: inside the data, one behind the other, the smallest first
        uint32_t places = data ? 2 : levels;
        if (indexSize - at < 8 * (size_t)places) return "its index is cut off";
        const char *wrong = data ? ReadDataPlace(e, pack->index + at, indexAt) : NULL;
        if (wrong) return wrong;
        for (uint32_t l = 0; l < levels; l++) e->offset[l] = Get64(pack->index + at + 8 * l);
        at += 8 * (size_t)places;
        uint64_t place = data ? HEADER_SIZE : e->offset[levels - 1], bytes = data ? 0 : R3D_GetTexturePackRangeSize(e, 0, e->levels - 1);
        if (place < HEADER_SIZE || place % 16 != 0 || place > indexAt || bytes > indexAt - place)
            return "a texture's levels are outside the file";
        for (int l = e->levels - 1; l >= 0; l--) {
            if (e->offset[l] != place) return "a texture's levels are not in one piece";
            place += R3D_GetTexturePackLevelSize(e->width, e->height, l);
        }

        // The key: not empty, no NUL inside, ended by one
        if (keyLen < 1 || keyLen >= indexSize - at) return "a texture's name is cut off";
        e->key = pack->index + at;
        if (memchr(e->key, 0, keyLen + 1) != e->key + keyLen) return "a texture's name is damaged";
        size_t padded = ((size_t)keyLen + 1 + 7) / 8 * 8;
        if (padded > indexSize - at) return "its index is cut off";
        at += padded;
    }
    return at == indexSize ? NULL : "its index is longer than its textures";
}

const char *R3D_OpenTexturePack(R3D_TexturePack *pack, const char *path)
{
    *pack = (R3D_TexturePack){ 0 };
    uint64_t size = 0;
    if (!(pack->file = FileOpen(path, &size))) return "cannot open it";

    // The header
    const char *error = NULL;
    char head[HEADER_SIZE];
    uint64_t indexAt = 0;
    size_t indexSize = 0;
    if (size < HEADER_SIZE) error = "it is shorter than its header";
    else if (!FileRead(pack->file, 0, head, sizeof(head))) error = "cannot read it";
    else if (memcmp(head, MAGIC, 8) != 0) error = "it is not a texture pack";
    else if (Get32(head + 12) != BYTE_ORDER_TAG) error = "it was written in another byte order";
    else if (Get32(head + 8) < 1 || Get32(head + 8) > R3D_TEXTURE_PACK_VERSION) error = "it has another version than this program reads: write it again";
    else if (Get64(head + 16) != size) error = "it is not complete (another size than it was written with)";
    else {
        indexAt = Get64(head + 24);
        uint32_t count = Get32(head + 32);
        if (indexAt < HEADER_SIZE || indexAt > size || size - indexAt > SIZE_MAX / 2) error = "its index is outside the file";
        else if (count > (size - indexAt) / 40 || count > INT_MAX) error = "it has more textures than its index holds";
        pack->count = error ? 0 : (int)count;
        indexSize = error ? 0 : (size_t)(size - indexAt);
    }

    // The index
    if (!error) {
        size_t n = pack->count > 0 ? (size_t)pack->count : 1;
        int *scratch = malloc(sizeof(int) * n);
        pack->size = size;
        pack->index = malloc(indexSize + 1);
        pack->entries = calloc(n, sizeof(R3D_TexturePackEntry));
        pack->order = malloc(sizeof(int) * n);
        if (!scratch || !pack->index || !pack->entries || !pack->order) error = "out of memory";
        else if (!FileRead(pack->file, indexAt, pack->index, indexSize)) error = "cannot read it";
        else if (Hash(Hash(FNV_START, head, HASHED_SIZE), pack->index, indexSize) != Get64(head + HASHED_SIZE)) error = "its index is damaged";
        else error = ReadIndex(pack, Get32(head + 8), indexAt, indexSize);
        if (!error) {
            for (int i = 0; i < pack->count; i++) pack->order[i] = i;
            SortOrder(pack->entries, pack->order, scratch, pack->count);
            for (int i = 1; i < pack->count && !error; i++)
                if (CompareEntries(&pack->entries[pack->order[i - 1]], &pack->entries[pack->order[i]]) == 0) error = "it has a texture twice";
        }
        free(scratch);
    }
    if (error) R3D_CloseTexturePack(pack);
    return error;
}

void R3D_CloseTexturePack(R3D_TexturePack *pack)
{
    if (pack->file) FileClose(pack->file);
    free(pack->entries);
    free(pack->order);
    free(pack->index);
    *pack = (R3D_TexturePack){ 0 };
}

int R3D_FindTexturePackEntry(const R3D_TexturePack *pack, const char *key, bool isColor)
{
    R3D_TexturePackEntry want = { .key = key, .isColor = isColor };
    for (int from = 0, to = pack->count; from < to; ) {
        int mid = from + (to - from) / 2, c = CompareEntries(&want, &pack->entries[pack->order[mid]]);
        if (c == 0) return pack->order[mid];
        if (c < 0) to = mid;
        else from = mid + 1;
    }
    return -1;
}

bool R3D_ReadTexturePackLevels(const R3D_TexturePack *pack, int entry, int first, int last, void *out)
{
    if (entry < 0 || entry >= pack->count) return false;
    const R3D_TexturePackEntry *e = &pack->entries[entry];
    if (first < 0 || first > last || last >= e->levels) return false;
    return FileRead(pack->file, e->offset[last], out, R3D_GetTexturePackRangeSize(e, first, last));
}

bool R3D_ReadTexturePackData(const R3D_TexturePack *pack, int entry, void *out)
{
    if (entry < 0 || entry >= pack->count || pack->entries[entry].dataSize == 0) return false;
    return FileRead(pack->file, pack->entries[entry].offset[0], out, pack->entries[entry].dataSize);
}

// #endregion

// #region Writer

static void Put32(char *p, uint32_t v) { memcpy(p, &v, 4); }
static void Put64(char *p, uint64_t v) { memcpy(p, &v, 8); }

static const char *Write(R3D_TexturePackWriter *w, const void *data, size_t size)
{
    if (size > 0 && fwrite(data, 1, size, w->file) != size) return w->error = "cannot write it (is the disk full?)";
    w->at += size;
    return NULL;
}

const char *R3D_BeginTexturePack(R3D_TexturePackWriter *w, const char *path)
{
    *w = (R3D_TexturePackWriter){ 0 };
    size_t n = strlen(path) + 1;
    w->path = malloc(n);
    w->partial = malloc(n + 8);
    if (!w->path || !w->partial) return w->error = "out of memory";
    memcpy(w->path, path, n);
    snprintf(w->partial, n + 8, "%s.partial", path);
    if (!(w->file = fopen(w->partial, "wb"))) return w->error = "cannot create it";
    char head[HEADER_SIZE] = { 0 };         // (written again at the end)
    return Write(w, head, sizeof(head));
}

bool R3D_IsInTexturePack(const R3D_TexturePackWriter *w, const char *key, bool isColor)
{
    for (int i = 0; i < w->count; i++)
        if (w->entries[i].isColor == isColor && strcmp(w->entries[i].key, key) == 0) return true;
    return false;
}

// A new entry with its own copy of the key. NULL: out of memory (w->error)
static R3D_TexturePackEntry *NewEntry(R3D_TexturePackWriter *w, const R3D_TexturePackEntry *e)
{
    if (w->count == w->capacity) {
        int cap = w->capacity ? 2 * w->capacity : 64;
        R3D_TexturePackEntry *grown = realloc(w->entries, sizeof(R3D_TexturePackEntry) * (size_t)cap);
        if (!grown) { w->error = "out of memory"; return NULL; }
        w->entries = grown;
        w->capacity = cap;
    }
    size_t n = strlen(e->key) + 1;
    char *key = malloc(n);
    if (!key) { w->error = "out of memory"; return NULL; }
    memcpy(key, e->key, n);
    R3D_TexturePackEntry *to = &w->entries[w->count++];
    *to = *e;
    to->key = key;
    return to;
}

const char *R3D_AddTexturePackData(R3D_TexturePackWriter *w, const char *key, const void *data, size_t size)
{
    if (w->error) return w->error;
    if (!key || !key[0] || strlen(key) > INT_MAX / 2 || size < 1 || R3D_IsInTexturePack(w, key, false)) return w->error = "data the format can't hold, or twice";
    R3D_TexturePackEntry *to = NewEntry(w, &(R3D_TexturePackEntry){ .key = key, .dataSize = size });
    if (!to) return w->error;
    to->offset[0] = w->at;
    static const char zeros[16];            // (every entry begins on a multiple of 16)
    return Write(w, data, size) ? w->error : Write(w, zeros, (16 - size % 16) % 16);
}

const char *R3D_AddTexturePackLevels(R3D_TexturePackWriter *w, const R3D_TexturePackEntry *e, const void *data)
{
    if (w->error) return w->error;
    if (!e->key || !e->key[0] || strlen(e->key) > INT_MAX / 2 || e->format < 0 || e->width < 1 || e->height < 1 || e->width > SIDE_MAX ||
        e->height > SIDE_MAX || e->levels < 1 || e->levels > FullLevels(e->width, e->height) || R3D_IsInTexturePack(w, e->key, e->isColor))
        return w->error = "a texture the format can't hold, or one twice";
    R3D_TexturePackEntry *to = NewEntry(w, e);
    if (!to) return w->error;
    to->dataSize = 0;
    unsigned long long place = w->at;
    for (int l = e->levels - 1; l >= 0; l--) {
        to->offset[l] = place;
        place += R3D_GetTexturePackLevelSize(e->width, e->height, l);
    }
    return Write(w, data, R3D_GetTexturePackRangeSize(e, 0, e->levels - 1));
}

// How many numbers the index has of where an entry is
static int Places(const R3D_TexturePackEntry *e) { return e->dataSize > 0 ? 2 : e->levels; }

// The index behind the levels, then the header that names it
static const char *WriteIndex(R3D_TexturePackWriter *w)
{
    uint64_t indexAt = w->at;
    size_t size = 0, at = 0;
    for (int i = 0; i < w->count; i++) size += RECORD_SIZE + 8 * (size_t)Places(&w->entries[i]) + (strlen(w->entries[i].key) + 8) / 8 * 8;
    char *index = calloc(size > 0 ? size : 1, 1);
    if (!index) return w->error = "out of memory";
    for (int i = 0; i < w->count; i++) {
        const R3D_TexturePackEntry *e = &w->entries[i];
        char *p = index + at;
        size_t keyLen = strlen(e->key);
        Put32(p, (uint32_t)keyLen);
        Put32(p + 4, e->dataSize > 0 ? FLAG_DATA : (e->isColor ? FLAG_COLOR : 0u) | (e->solid ? FLAG_SOLID : 0u));
        Put32(p + 8, (uint32_t)e->width);
        Put32(p + 12, (uint32_t)e->height);
        Put32(p + 16, (uint32_t)e->levels);
        Put32(p + 20, (uint32_t)e->format);
        Put64(p + 24, e->sourceSize);
        Put64(p + 32, e->sourceHash);
        Put64(p + 40, e->sourceStamp);
        for (int l = 0; l < e->levels; l++) Put64(p + RECORD_SIZE + 8 * l, e->offset[l]);
        if (e->dataSize > 0) {
            Put64(p + RECORD_SIZE, e->offset[0]);
            Put64(p + RECORD_SIZE + 8, e->dataSize);
        }
        memcpy(p + RECORD_SIZE + 8 * (size_t)Places(e), e->key, keyLen);
        at += RECORD_SIZE + 8 * (size_t)Places(e) + (keyLen + 8) / 8 * 8;
    }

    char head[HEADER_SIZE] = { 0 };
    memcpy(head, MAGIC, 8);
    Put32(head + 8, R3D_TEXTURE_PACK_VERSION);
    Put32(head + 12, BYTE_ORDER_TAG);
    Put64(head + 16, indexAt + size);
    Put64(head + 24, indexAt);
    Put32(head + 32, (uint32_t)w->count);
    Put64(head + HASHED_SIZE, Hash(Hash(FNV_START, head, HASHED_SIZE), index, size));
    if (!Write(w, index, size)) {
        if (fseek(w->file, 0, SEEK_SET) != 0) w->error = "cannot write it";
        else Write(w, head, sizeof(head));
    }
    free(index);
    return w->error;
}

const char *R3D_EndTexturePack(R3D_TexturePackWriter *w, bool keep)
{
    if (keep && !w->error) WriteIndex(w);
    if (w->file && fclose(w->file) != 0 && !w->error) w->error = "cannot write it (is the disk full?)";
    if (keep && !w->error) {
#ifdef _WIN32
        if (!MoveFileExA(w->partial, w->path, MOVEFILE_REPLACE_EXISTING)) w->error = "cannot give the finished file its name";
#else
        if (rename(w->partial, w->path) != 0) w->error = "cannot give the finished file its name";
#endif
    }
    if (w->file && (!keep || w->error)) remove(w->partial);
    const char *error = w->error;
    for (int i = 0; i < w->count; i++) free((char *)w->entries[i].key);
    free(w->entries);
    free(w->path);
    free(w->partial);
    *w = (R3D_TexturePackWriter){ 0 };
    return error;
}

// #endregion
