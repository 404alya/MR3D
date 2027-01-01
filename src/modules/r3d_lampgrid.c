/* r3d_lampgrid.c -- Internal R3D lamp grid module */

#include "./r3d_lampgrid.h"
#include <raymath.h>
#include <string.h>

#include "../common/r3d_helper.h"
#include "./r3d_light.h"

#define GRID_X 32
#define GRID_Y 16
#define GRID_Z 32
#define CELLS (GRID_X * GRID_Y * GRID_Z)
#define CELL_SIZE 4.0f          //< metres

#define CELL_LAMPS 16           //< the most lamps a cell keeps, LIT_CELL_LAMPS in lit.frag
#define TEXEL_LAMPS 8           //< a cell has two texels: the second only where it keeps more than these
#define NO_LAMP 0x7FFF
#define MORE_LAMPS 0x8000       //< on the last number of a cell's first texel: it has a second one

#define LAMP_TEXELS 12          //< Lit_Lamp() in lit.frag
#define ROW_LAMPS 64

_Static_assert(CELL_LAMPS == 2 * TEXEL_LAMPS, "a cell has two texels");

typedef struct {
    Vector4 texel[LAMP_TEXELS];
} lamp_t;

typedef struct {
    float strength[CELL_LAMPS];
    uint16_t lamp[CELL_LAMPS];
    uint8_t corners[CELL_LAMPS];
    int count;
} cell_t;

// A lamp that reaches a cell with no room for it
typedef struct {
    int cell;
    uint16_t lamp;
} left_out_t;

static struct {
    // `room` lamps each; the texture has as many (whole rows)
    lamp_t* lamps;
    lamp_t* previous;           //< what the textures hold
    int count, previousCount, room;

    cell_t* cells;              //< CELLS
    left_out_t* leftOut;
    int leftOutCount, leftOutRoom;

    // CELLS * CELL_LAMPS each, what goes into the textures: a row has the first texels of its cells, then
    // the second ones, so those most cells don't need stay out of the way of the others
    uint16_t* numbers;
    uint8_t* corners;

    bool hasMore, hasFades;     //< since when a cell first had a second texel, left a lamp out: they stay

    Vector3 min;                //< the grid's corner in the world
    GLuint cellTexture, cornerTexture, lampTexture;
} GRID;

static GLuint create_texture(GLenum target)
{
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(target, id);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (target == GL_TEXTURE_3D) glTexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    return id;
}

static void create_grid(void)
{
    GRID.cells = r3d_zalloc(CELLS * sizeof(*GRID.cells));
    GRID.numbers = r3d_zalloc(CELLS * CELL_LAMPS * sizeof(*GRID.numbers));
    GRID.corners = r3d_zalloc(CELLS * CELL_LAMPS * sizeof(*GRID.corners));

    GRID.cellTexture = create_texture(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA32UI, 2 * GRID_X, GRID_Y, GRID_Z, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, NULL);

    GRID.cornerTexture = create_texture(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RG32UI, 2 * GRID_X, GRID_Y, GRID_Z, 0, GL_RG_INTEGER, GL_UNSIGNED_INT, NULL);
    glBindTexture(GL_TEXTURE_3D, 0);

    GRID.lampTexture = create_texture(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
}

static void reserve_lamps(int count)
{
    if (count <= GRID.room) return;

    int room = GRID.room > 0 ? GRID.room : ROW_LAMPS;
    while (room < count) room *= 2;     // (whole rows)
    GRID.lamps = r3d_realloc(GRID.lamps, (size_t)room * sizeof(*GRID.lamps));
    GRID.previous = r3d_realloc(GRID.previous, (size_t)room * sizeof(*GRID.previous));
    GRID.previousCount = 0;             // (the new texture is empty)
    GRID.room = room;

    glBindTexture(GL_TEXTURE_2D, GRID.lampTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, ROW_LAMPS * LAMP_TEXELS, room / ROW_LAMPS, 0, GL_RGBA, GL_FLOAT, NULL);
    glBindTexture(GL_TEXTURE_2D, 0);
}

static lamp_t pack_lamp(const r3d_light_data_t* l)
{
    bool spot = l->type == R3D_LIGHT_SPOT;
    bool shadow = l->shadowLayer >= 0 && l->shadowOpacity > 0.0f;

    lamp_t lamp = {{
        [0] = { l->position.x, l->position.y, l->position.z, 1.0f / R3D_MAX(l->range, 1e-3f) },
        [1] = { l->color.x * l->energy, l->color.y * l->energy, l->color.z * l->energy, l->falloff },
        [2] = { l->direction.x, l->direction.y, l->direction.z, spot ? 1.0f : 0.0f },
        [3] = { spot ? 1.0f / R3D_MAX(l->innerCutOff - l->outerCutOff, 1e-5f) : 0.0f, l->outerCutOff, l->specular, l->fill },
        [4] = { l->clipMin.x, l->clipMin.y, l->clipMin.z, shadow ? (float)l->shadowLayer : -1.0f },
        [5] = { l->clipMax.x, l->clipMax.y, l->clipMax.z, (float)l->shadowTier },
    }};
    if (!shadow) return lamp;

    lamp.texel[6] = (Vector4) { l->shadowSoftness, l->shadowOpacity, l->shadowDepthBias, l->shadowSlopeBias };
    lamp.texel[7].x = l->shadowFar;
    if (spot)
    {
        const Matrix* m = &l->viewProj;
        lamp.texel[8]  = (Vector4) { m->m0, m->m4, m->m8, m->m12 };
        lamp.texel[9]  = (Vector4) { m->m1, m->m5, m->m9, m->m13 };
        lamp.texel[10] = (Vector4) { m->m2, m->m6, m->m10, m->m14 };
        lamp.texel[11] = (Vector4) { m->m3, m->m7, m->m11, m->m15 };
    }
    return lamp;
}

// Whether two lamps light the same places equally (all but the shadow)
static bool same_light(const lamp_t* a, const lamp_t* b)
{
    return memcmp(a->texel, b->texel, 4 * sizeof(Vector4)) == 0
        && memcmp(&a->texel[4], &b->texel[4], sizeof(Vector3)) == 0
        && memcmp(&a->texel[5], &b->texel[5], sizeof(Vector3)) == 0;
}

// Whether the cell's bounding sphere is out of a spot light's cone
static bool out_of_cone(Vector3 toCell, Vector3 direction, float cosCut)
{
    const float radius = 0.8660254f * CELL_SIZE;
    float along = Vector3DotProduct(toCell, direction);
    float across = sqrtf(R3D_MAX(Vector3LengthSqr(toCell) - along * along, 0.0f));
    float sinCut = sqrtf(R3D_MAX(1.0f - cosCut * cosCut, 0.0f));
    return cosCut * across - sinCut * along > radius;
}

static void leave_out(int cell, uint16_t lamp)
{
    if (GRID.leftOutCount == GRID.leftOutRoom)
    {
        GRID.leftOutRoom = GRID.leftOutRoom > 0 ? 2 * GRID.leftOutRoom : 1024;
        GRID.leftOut = r3d_realloc(GRID.leftOut, (size_t)GRID.leftOutRoom * sizeof(*GRID.leftOut));
    }
    GRID.leftOut[GRID.leftOutCount++] = (left_out_t) { cell, lamp };
}

static void rank_lamp(int index, float strength, uint16_t lamp)
{
    cell_t* cell = &GRID.cells[index];
    int at = cell->count;
    if (at == CELL_LAMPS)
    {
        bool stronger = strength > cell->strength[CELL_LAMPS - 1];
        leave_out(index, stronger ? cell->lamp[CELL_LAMPS - 1] : lamp);
        if (!stronger) return;
        at = CELL_LAMPS - 1;
    }
    else cell->count++;

    for (; at > 0 && cell->strength[at - 1] < strength; at--)
    {
        cell->strength[at] = cell->strength[at - 1];
        cell->lamp[at] = cell->lamp[at - 1];
    }
    cell->strength[at] = strength;
    cell->lamp[at] = lamp;
}

static void add_lamp(int index)
{
    const Vector4* t = GRID.lamps[index].texel;
    Vector3 position = { t[0].x, t[0].y, t[0].z };
    Vector3 direction = { t[2].x, t[2].y, t[2].z };
    float range = 1.0f / t[0].w;
    float power = t[1].x + t[1].y + t[1].z;
    if (power <= 0.0f) return;

    // The cells its box touches
    Vector3 lo = Vector3Max(Vector3SubtractValue(position, range), (Vector3) { t[4].x, t[4].y, t[4].z });
    Vector3 hi = Vector3Min(Vector3AddValue(position, range), (Vector3) { t[5].x, t[5].y, t[5].z });
    lo = Vector3Scale(Vector3Subtract(lo, GRID.min), 1.0f / CELL_SIZE);
    hi = Vector3Scale(Vector3Subtract(hi, GRID.min), 1.0f / CELL_SIZE);
    if (hi.x < 0.0f || hi.y < 0.0f || hi.z < 0.0f || lo.x >= GRID_X || lo.y >= GRID_Y || lo.z >= GRID_Z) return;
    int x0 = (int)R3D_MAX(lo.x, 0.0f), x1 = (int)R3D_MIN(hi.x, GRID_X - 1.0f);
    int y0 = (int)R3D_MAX(lo.y, 0.0f), y1 = (int)R3D_MIN(hi.y, GRID_Y - 1.0f);
    int z0 = (int)R3D_MAX(lo.z, 0.0f), z1 = (int)R3D_MIN(hi.z, GRID_Z - 1.0f);

    for (int z = z0; z <= z1; z++)
    for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++)
    {
        Vector3 corner = { GRID.min.x + x * CELL_SIZE, GRID.min.y + y * CELL_SIZE, GRID.min.z + z * CELL_SIZE };
        Vector3 center = Vector3AddValue(corner, 0.5f * CELL_SIZE);
        Vector3 nearest = Vector3Clamp(position, corner, Vector3AddValue(corner, CELL_SIZE));
        float reach = 1.0f - Vector3Distance(nearest, position) / range;
        if (reach <= 0.0f) continue;
        if (t[2].w > 0.5f && out_of_cone(Vector3Subtract(center, position), direction, t[3].y)) continue;

        // Ranked by what it gives the whole cell: its strength in the middle, and a little of the most
        // it reaches anywhere, for a small lamp in a corner
        float middle = R3D_MAX(1.0f - Vector3Distance(center, position) / range, 0.0f);
        float strength = power * (powf(middle, t[1].w) + 0.1f * powf(reach, t[1].w));
        rank_lamp((z * GRID_Y + y) * GRID_X + x, strength, (uint16_t)index);
    }
}

// Where a cell leaves a lamp out, the cells around it that have the lamp let it fade: it is gone at
// the corners they share, so no edge shows at the border
static void fade_left_out(void)
{
    for (int i = 0; i < GRID.leftOutCount; i++)
    {
        int cell = GRID.leftOut[i].cell;
        int lamp = GRID.leftOut[i].lamp;
        int cx = cell % GRID_X, cy = cell / GRID_X % GRID_Y, cz = cell / (GRID_X * GRID_Y);

        for (int z = R3D_MAX(cz - 1, 0); z <= R3D_MIN(cz + 1, GRID_Z - 1); z++)
        for (int y = R3D_MAX(cy - 1, 0); y <= R3D_MIN(cy + 1, GRID_Y - 1); y++)
        for (int x = R3D_MAX(cx - 1, 0); x <= R3D_MIN(cx + 1, GRID_X - 1); x++)
        {
            cell_t* other = &GRID.cells[(z * GRID_Y + y) * GRID_X + x];
            int k = 0;
            while (k < other->count && other->lamp[k] != lamp) k++;
            if (k == other->count) continue;

            // Corner c of a cell is at x + (c & 1), y + (c >> 1 & 1), z + (c >> 2)
            uint8_t shared = 0xFF;
            if (x != cx) shared &= x > cx ? 0x55 : 0xAA;
            if (y != cy) shared &= y > cy ? 0x33 : 0xCC;
            if (z != cz) shared &= z > cz ? 0x0F : 0xF0;
            other->corners[k] &= (uint8_t)~shared;
            GRID.hasFades = true;
        }
    }
}

static void fill_grid(void)
{
    for (int i = 0; i < CELLS; i++) GRID.cells[i].count = 0;
    GRID.leftOutCount = 0;
    for (int i = 0; i < GRID.count; i++) add_lamp(i);

    for (int i = 0; i < CELLS; i++) memset(GRID.cells[i].corners, 0xFF, sizeof(GRID.cells[i].corners));
    fade_left_out();

    for (int i = 0; i < CELLS; i++)
    {
        const cell_t* cell = &GRID.cells[i];
        GRID.hasMore |= cell->count > TEXEL_LAMPS;
        int x = i % GRID_X, row = i / GRID_X;
        for (int half = 0; half < 2; half++)
        {
            int to = ((2 * row + half) * GRID_X + x) * TEXEL_LAMPS;
            for (int k = 0; k < TEXEL_LAMPS; k++)
            {
                int from = half * TEXEL_LAMPS + k;
                GRID.numbers[to + k] = from < cell->count ? cell->lamp[from] : NO_LAMP;
            }
            if (half == 0 && cell->count > TEXEL_LAMPS) GRID.numbers[to + TEXEL_LAMPS - 1] |= MORE_LAMPS;
            memcpy(&GRID.corners[to], &cell->corners[half * TEXEL_LAMPS], TEXEL_LAMPS);
        }
    }

    // (several numbers to a component, the first in the lowest bits: the memory of a little-endian machine)
    glBindTexture(GL_TEXTURE_3D, GRID.cellTexture);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 2 * GRID_X, GRID_Y, GRID_Z, GL_RGBA_INTEGER, GL_UNSIGNED_INT, GRID.numbers);
    glBindTexture(GL_TEXTURE_3D, GRID.cornerTexture);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 2 * GRID_X, GRID_Y, GRID_Z, GL_RG_INTEGER, GL_UNSIGNED_INT, GRID.corners);
    glBindTexture(GL_TEXTURE_3D, 0);
}

bool r3d_lampgrid_update(Vector3 eye)
{
    int count = R3D_MIN((int)R3D_LIST_LENGTH(R3D_MOD_LIGHT.listLamps), NO_LAMP);
    bool create = GRID.cells == NULL;
    if (create && count == 0) return false;

    glActiveTexture(GL_TEXTURE0);       // (the unit r3d_shader_bind_sampler leaves free)
    if (create) create_grid();
    reserve_lamps(count);
    for (int i = 0; i < count; i++) GRID.lamps[i] = pack_lamp(&R3D_LIST_GET(R3D_MOD_LIGHT.listLamps, r3d_light_data_t, i));
    GRID.count = count;

    Vector3 min = {
        (floorf(eye.x / CELL_SIZE) - GRID_X / 2) * CELL_SIZE,
        (floorf(eye.y / CELL_SIZE) - GRID_Y / 2) * CELL_SIZE,
        (floorf(eye.z / CELL_SIZE) - GRID_Z / 2) * CELL_SIZE,
    };

    bool upload = count != GRID.previousCount || memcmp(GRID.lamps, GRID.previous, (size_t)count * sizeof(lamp_t)) != 0;
    bool fill = create || count != GRID.previousCount || memcmp(&min, &GRID.min, sizeof(min)) != 0;
    for (int i = 0; upload && !fill && i < count; i++) fill = !same_light(&GRID.lamps[i], &GRID.previous[i]);

    if (upload && count > 0)
    {
        int rows = (count + ROW_LAMPS - 1) / ROW_LAMPS;     // (room is whole rows)
        glBindTexture(GL_TEXTURE_2D, GRID.lampTexture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ROW_LAMPS * LAMP_TEXELS, rows, GL_RGBA, GL_FLOAT, GRID.lamps);
        glBindTexture(GL_TEXTURE_2D, 0);
        memcpy(GRID.previous, GRID.lamps, (size_t)count * sizeof(lamp_t));
    }
    GRID.previousCount = count;
    GRID.min = min;
    if (fill) fill_grid();
    return true;
}

Vector4 r3d_lampgrid_origin(void)
{
    return (Vector4) { GRID.min.x, GRID.min.y, GRID.min.z, 1.0f / CELL_SIZE };
}

bool r3d_lampgrid_has_more(void)
{
    return GRID.hasMore;
}

bool r3d_lampgrid_has_fades(void)
{
    return GRID.hasFades;
}

GLuint r3d_lampgrid_cells(void)
{
    return GRID.cellTexture;
}

GLuint r3d_lampgrid_corners(void)
{
    return GRID.cornerTexture;
}

GLuint r3d_lampgrid_lamps(void)
{
    return GRID.lampTexture;
}

void r3d_lampgrid_quit(void)
{
    if (GRID.cells != NULL)
    {
        glDeleteTextures(1, &GRID.cellTexture);
        glDeleteTextures(1, &GRID.cornerTexture);
        glDeleteTextures(1, &GRID.lampTexture);
    }
    r3d_free(GRID.lamps);
    r3d_free(GRID.previous);
    r3d_free(GRID.cells);
    r3d_free(GRID.numbers);
    r3d_free(GRID.corners);
    r3d_free(GRID.leftOut);
    memset(&GRID, 0, sizeof(GRID));
}
