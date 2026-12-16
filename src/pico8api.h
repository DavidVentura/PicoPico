#ifndef PICO8_API_H
#define PICO8_API_H
#include "data.h"
#if 0
#include "pico8_compiled_api.h" // temporary split as data.h has a bunch of crap
#endif
GraphicsMemory graphics;
// the map's top half; its bottom half is the lower half of the sprite sheet (0x1000-0x1fff), kept there alone so
// that sset, poke and mset all see each other's writes
uint8_t map_data[32 * 128];

// The sprite sheet packed as the screen is, two pixels to a byte, while drawing goes into it (0x5f55 = 0x00), and
// NULL otherwise. While it is set it is the sheet, and the unpacked one is brought up to date when drawing moves on.
uint8_t* sheet_drawn;
// what sheet_drawn points to, allocated by engine_init
uint8_t* sheet_staging;
// the 8KB peek and poke reach at 0x0000 and sprites are drawn from when it isn't the cart's sheet kept unpacked (see
// gfx_window_update), NULL when it is
uint8_t* gfx_window;

// byte i of the sprite sheet itself, as pico-8's map reads it whatever 0x5f54 says
static inline uint8_t sheet_byte(uint16_t i) {
    if (sheet_drawn != NULL) return sheet_drawn[i];
    const uint8_t* pixels = &graphics.game.sprite_data[i * 2];
    return pixels[0] | pixels[1] << 4;
}

static inline void sheet_byte_set(uint16_t i, uint8_t value) {
    if (sheet_drawn != NULL) {
        sheet_drawn[i] = value;
        return;
    }
    uint8_t* pixels = &graphics.game.sprite_data[i * 2];
    pixels[0] = value & 0x0f;
    pixels[1] = value >> 4;
}

// The map as 0x5f56 and 0x5f57 place it: cell x, y is the byte at base + y * width + x, which goes on from 0x1000
// past the end of 0x2fff. The cart's own map is 128 wide at 0x2000, so its rows from 32 on are the sprite sheet's
// lower half.
typedef struct {
    uint16_t base;
    uint16_t width;
    uint16_t height;
    // the rows from 0 that are the cart's own map's top half in map_data: 32, or 0 for a map anywhere else
    uint16_t own_rows;
} MapLayout;

MapLayout map_layout = {.base = 0x2000, .width = 128, .height = 64, .own_rows = 32};

// where cell x, y is: in 0x1000-0x2fff, the sprite sheet's lower half and the map, or in upper memory
static inline uint32_t map_cell_address(uint16_t x, uint16_t y) {
    if (map_layout.own_rows != 0) return y < 32 ? 0x2000 + y * 128 + x : 0x1000 + (y - 32) * 128 + x;
    uint32_t addr = map_layout.base + (uint32_t)y * map_layout.width + x;
    return map_layout.base < UPPER_RAM_START && addr >= 0x3000 ? addr - 0x2000 : addr;
}

// x below map_layout.width and y below its height
static inline uint8_t map_cell(uint16_t x, uint16_t y) {
    if (y < map_layout.own_rows) return map_data[y * 128 + x];
    uint32_t addr = map_cell_address(x, y);
    if (addr >= UPPER_RAM_START) return upper_ram[addr - UPPER_RAM_START];
    return addr >= 0x2000 ? map_data[addr - 0x2000] : sheet_byte(addr);
}

static inline void map_cell_set(uint16_t x, uint16_t y, uint8_t sprite) {
    uint32_t addr = map_cell_address(x, y);
    if (addr >= UPPER_RAM_START) upper_ram[addr - UPPER_RAM_START] = sprite;
    else if (addr >= 0x2000) map_data[addr - 0x2000] = sprite;
    else sheet_byte_set(addr, sprite);
}
uint32_t bootup_time;
palidx_t frontbuffer[SCREEN_WIDTH/2*SCREEN_HEIGHT];
// where drawing goes: the screen, or upper memory when a cart moves it there with poke(0x5f55)
palidx_t* draw_target = frontbuffer;

color_t palette[] = {
    to_rgb565(0, 0, 0),         //	black
    to_rgb565(29, 43, 83),      //	dark-blue
    to_rgb565(126, 37, 83),     //	dark-purple
    to_rgb565(0, 135, 81),      //	dark-green
    to_rgb565(171, 82, 54),     //	brown
    to_rgb565(95, 87, 79),      //	dark-grey
    to_rgb565(194, 195, 199),   //	light-grey
    to_rgb565(255, 241, 232),   //	white
    to_rgb565(255, 0, 77),      //	red
    to_rgb565(255, 163, 0),     //	orange
    to_rgb565(255, 236, 39),    //	yellow
    to_rgb565(0, 228, 54),      //	green
    to_rgb565(41, 173, 255),    //	blue
    to_rgb565(131, 118, 156),   //	lavender
    to_rgb565(255, 119, 168),   //	pink
    to_rgb565(255, 204, 170),   //	light-peach 
};

uint8_t pal_map[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
// counts changes to pal_map and drawstate.transparency, for what's made from them and kept until they change
static uint32_t draw_colors_changes;
const uint8_t orig_pal_map[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
// the screen palette as pico-8 keeps it at 0x5f10: 0-15, or 128-143 for the secret colors; palette[] is the
// color each one shows, which the backends read
uint8_t screen_palette[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

// what a screen palette entry shows: one of the 16 colors, or with 0x80 one of the secret ones
static inline color_t screen_entry_color(uint8_t shown) {
    return (shown & 0x80) ? secret_palette[shown & 0xF] : original_palette[shown & 0xF];
}

static inline void screen_color_set(uint8_t color, uint8_t shown) {
    screen_palette[color & 0xF] = shown & 0x8F;
    palette[color & 0xF] = screen_entry_color(shown);
}
#endif
