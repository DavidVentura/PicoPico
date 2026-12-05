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

// x in 0..127 and y in 0..63
static inline uint8_t map_cell(uint8_t x, uint8_t y) {
    if (y < 32) return map_data[y * 128 + x];
    const uint8_t* pixels = &graphics.game.sprite_data[(0x1000 + (y - 32) * 128 + x) * 2];
    return pixels[0] | pixels[1] << 4;
}

static inline void map_cell_set(uint8_t x, uint8_t y, uint8_t sprite) {
    if (y < 32) {
        map_data[y * 128 + x] = sprite;
        return;
    }
    uint8_t* pixels = &graphics.game.sprite_data[(0x1000 + (y - 32) * 128 + x) * 2];
    pixels[0] = sprite & 0x0f;
    pixels[1] = sprite >> 4;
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
// counts changes to pal_map and drawstate.transparent, for what's made from them and kept until they change
static uint32_t draw_colors_changes;
const uint8_t orig_pal_map[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
// the screen palette as pico-8 keeps it at 0x5f10: 0-15, or 128-143 for the secret colors; palette[] is the
// color each one shows, which the backends read
uint8_t screen_palette[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

static inline void screen_color_set(uint8_t color, uint8_t shown) {
    screen_palette[color & 0xF] = shown & 0x8F;
    palette[color & 0xF] = (shown & 0x80) ? secret_palette[shown & 0xF] : original_palette[shown & 0xF];
}
#endif
