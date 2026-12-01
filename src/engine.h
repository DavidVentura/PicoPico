#include "fix32.h"
#ifndef ENGINE_H
#define ENGINE_H

#define BTN_IDX_LEFT 	0
#define BTN_IDX_RIGHT 	1
#define BTN_IDX_UP 		2
#define BTN_IDX_DOWN 	3
#define BTN_IDX_A 		4
#define BTN_IDX_B 		5
// pico-8's btn(6): opens the pause menu
#define BTN_IDX_PAUSE 	6

void render(Spritesheet* s, uint16_t n, int16_t x0, int16_t y0, int paletteIdx, bool flip_x, bool flip_y);
void gfx_rrect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, palidx_t color, bool fill);
void render_stretched(Spritesheet* s, int16_t sx, int16_t sy, int16_t sw, int16_t sh, int16_t dx, int16_t dy, int16_t dw, int16_t dh, bool flip_x, bool flip_y);
void render_many(Spritesheet* s, uint16_t n, int16_t x0, int16_t y0, int paletteIdx, bool flip_x, bool flip_y, fix32_t width, fix32_t height);
inline void _fast_render(Spritesheet* s, uint16_t sx, uint16_t sy, int16_t x0, int16_t y0);
void reset_transparency();
void palettes_reset(void);
void draw_state_reset(void);
void cartParser(const GameCart* parsingCart);
// the cart whose data cartParser loaded last, for reload()
static const GameCart* loaded_cart;
void flip();

// how a running cart ends: CART_RUNNING is the main loop's first pass, run() restarts the cart, leaving
// through the pause menu exits to the cart menu, and load() starts the cart the handoff names
typedef enum { CART_RUNNING, CART_RESTART, CART_EXIT, CART_LOAD } CartEnd;
_Noreturn void cart_end(CartEnd how);
// the machine as pico-8 starts a cart: drawing state, palettes, memory and sound
void engine_reset_cart(void);
// drawing state, palettes and transparency as at boot, for the console's own screens
void engine_boot_look(void);
// hides the buttons held now from everything that reads input, until each is released
void input_ignore_held(void);
//static inline void put_pixel(uint8_t x, uint8_t y, const color_t p);
//uint16_t get_pixel(uint8_t x, uint8_t y);
// backend.h ?
volatile static bool suspended;
#endif
