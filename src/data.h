#ifndef DATA
#define DATA
#include <assert.h>
#include <stdint.h>
#include "fix32.h"
// On the ESP32 code runs from flash through a 32 KB cache, which a cart's code and the drawing it calls keep
// filling; a small function a cart calls between them misses it on nearly every branch. This keeps such a function
// in internal RAM, which doesn't miss. The engine functions that profiles find carts spending their frames in go
// there as well: in flash, where the firmware's layout happens to put them decides which of the cart's lines they
// evict, and with it how fast the cart runs.
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define CACHE_PROOF IRAM_ATTR
#else
#define CACHE_PROOF
#endif
// this does not include the "General use / extended map" 32KB chunk
// general use memory, cart data at 0x5e00, and the draw state and hardware registers from 0x5f00, which are
// kept for peek but mostly not acted on
uint8_t ram[0x6000 - 0x4300];
// 0x8000-0xffff, general purpose RAM since pico-8 0.2.4; allocated by engine_init (PSRAM on the console)
#define UPPER_RAM_START 0x8000
uint8_t* upper_ram;
// 0x3100-0x42ff: 64 music patterns of 4 bytes, then 64 sfx of 68 bytes
#define SOUND_START 0x3100
#define SOUND_SIZE 0x1200

// 0x5f36's bits, each changing how a part of the api behaves, as pico-8 0.2.7 reads them
#define FEATURES_REGISTER 0x5f36
typedef enum {
    // a radius whose fraction is .5 or more draws a circle a pixel wider and taller, its middle row and column doubled
    FEATURE_EVEN_CIRCLES = 0x02,
    // print leaves the cursor where the text ends instead of on the line under it
    FEATURE_PRINT_NO_NEWLINE = 0x04,
    // map() and tline() draw sprite 0 like any other
    FEATURE_SPRITE_ZERO = 0x08,
    // sget, mget and pget outside what they read give 0x5f59, 0x5f5a and 0x5f5b
    FEATURE_OUT_OF_RANGE_VALUES = 0x10,
    // serial(0x808)'s stream goes out without its low-pass filter
    FEATURE_PCM_UNFILTERED = 0x20,
    // print at the cursor doesn't scroll the screen up when it reaches the bottom
    FEATURE_PRINT_NO_SCROLL = 0x40,
    // print starts with its characters wrapping at the right edge, as "\^$" turns on
    FEATURE_PRINT_WRAP = 0x80,
} Feature;

static inline bool feature_on(Feature feature) {
    return ram[FEATURES_REGISTER - 0x4300] & feature;
}
typedef uint8_t  palidx_t;
typedef uint16_t color_t;

#include "native_cart.h"
#include "generated/static_game_data.h"
#define SAMPLE_RATE 22050
#define BUTTON_COUNT 7
uint8_t buttons[BUTTON_COUNT];
uint8_t buttons_frame[BUTTON_COUNT];

#define SAMPLES_PER_DURATION 183
const uint8_t NOTES_PER_SFX = 32;

struct Spritesheet {
	// aligned for map() reading a sprite's row as words
	uint8_t sprite_data[128 * 128] __attribute__((aligned(8))); // 16KB, could be 8 with nibble packing
	uint8_t flags[256];
};
typedef struct Spritesheet Spritesheet;

typedef union {
    Spritesheet game;
    Spritesheet label;
} GraphicsMemory;

typedef struct {
    const uint8_t* pixels;
    uint8_t rows;
} SpriteRows;

_Static_assert(sizeof(artifacts_font_lua) == 128 * 128, "font image must cover the sheet");
_Static_assert(sizeof(artifacts_hud_p8) % 128 == 0, "HUD image must contain complete rows");
_Static_assert(sizeof(artifacts_hud_p8) <= 128 * 128, "HUD image must fit the sheet");
static const SpriteRows font_image = {artifacts_font_lua, 128};
static const SpriteRows hud_image = {artifacts_hud_p8, sizeof(artifacts_hud_p8) / 128};

// a rectangle on the screen, right and bottom exclusive: nothing is drawn outside the clip
typedef struct {
	int16_t x0, y0, x1, y1;
} ClipBounds;

// tline's map coordinates have this many fraction bits unless a cart sets others, which makes 1 a map cell
#define TLINE_CELL_PRECISION 13
// a draw palette entry's bits that make its color transparent, and the one of them palt sets
#define PALETTE_TRANSPARENCY 0xf0
#define PALT_BIT 0x10

typedef struct DrawState_s {
	uint8_t     pen_color   ;
	uint8_t     bg_color    ;
	// the clip rectangle's corners as pico-8 keeps them at 0x5f20 (right and bottom exclusive), and the same kept
	// on the screen, which is what drawing checks every pixel against; clip_set() writes both
	uint8_t     clip_corners[4];
	ClipBounds  clip;
	int16_t     camera_x    ;
	int16_t     camera_y    ;
	uint16_t    line_x      ;
	uint16_t    line_y      ;
	uint8_t     cursor_x    ;
	uint8_t     cursor_y    ;
	// each draw palette entry's high nibble, as 0x5f00..0x5f0f hold it: palt sets and clears 0x10, but pico-8 keeps
	// whatever else a poke put there and draws a sprite color with any of these bits set as transparent
	uint8_t     transparency[16];
	// fillp: a 4x4 pattern over the screen; its set bits draw shapes in their secondary color (the high nibble
	// of the color argument), or nothing when the pattern is transparent
	int32_t     fill_value  ;
	uint16_t    fill_pattern;
	bool        fill_transparent;
	uint8_t     fill_secondary;
	// pico-8's screen transformation register (0x5f2c): how the screen is shown, not how it's drawn
	uint8_t     screen_mode;
	// tline(bits): the fraction bits of tline's map coordinates, 13 for coordinates in cells; reset() keeps it
	int16_t     tline_precision;
} DrawState_t;

DrawState_t DrawState;


DrawState_t drawstate = {
	.pen_color   = 6,
	.bg_color    = 0,
	.tline_precision = TLINE_CELL_PRECISION,
	.clip_corners = {0, 0, SCREEN_WIDTH, SCREEN_HEIGHT},
	.clip        = {0, 0, SCREEN_WIDTH, SCREEN_HEIGHT},
	.camera_x    = 0,
	.camera_y    = 0,
	.line_x      = 0,
	.line_y      = 0,
	.cursor_x    = 0,
	.cursor_y    = 0,
	.transparency = {0},
};

#define to_rgb565(r, g, b) (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))

// pico-8's 16 extra colors, which only the screen palette can show (pal(c, 128 + i, 1))
const color_t secret_palette[] = {
    to_rgb565(41, 24, 20), to_rgb565(17, 29, 53), to_rgb565(66, 33, 54), to_rgb565(18, 83, 89),
    to_rgb565(116, 47, 41), to_rgb565(73, 51, 59), to_rgb565(162, 136, 121), to_rgb565(243, 239, 125),
    to_rgb565(190, 18, 80), to_rgb565(255, 108, 36), to_rgb565(168, 231, 46), to_rgb565(0, 181, 67),
    to_rgb565(6, 90, 181), to_rgb565(117, 70, 101), to_rgb565(255, 110, 89), to_rgb565(255, 157, 129),
};

const color_t original_palette[] = {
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

#define MAX(x, y) (((x) > (y)) ? (x) : (y))
#define MIN(x, y) (((x) < (y)) ? (x) : (y))
#endif

