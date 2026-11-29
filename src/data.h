#ifndef DATA
#define DATA
#include <assert.h>
#include <stdint.h>
#include "fix32.h"
// this does not include the "General use / extended map" 32KB chunk
uint8_t ram[0x5DFF - 0x4300]; // 7KB
// 0x8000-0xffff, general purpose RAM since pico-8 0.2.4; allocated by engine_init (PSRAM on the console)
#define UPPER_RAM_START 0x8000
uint8_t* upper_ram;
// 0x3100-0x42ff: 64 music patterns of 4 bytes, then 64 sfx of 68 bytes
#define SOUND_START 0x3100
#define SOUND_SIZE 0x1200
typedef uint8_t  palidx_t;
typedef uint16_t color_t;

struct GameCart {
    const uint8_t  name_len;
    const char*    name;

    const uint16_t gff_len;
    const uint8_t* gff;

    const uint16_t gfx_len;
    const uint8_t* gfx;

    // pico-8's memory from SOUND_START: music patterns and sfx, in pico-8's layout
    const uint16_t sound_len;
    const uint8_t* sound;

    const uint16_t map_len;
    const uint8_t* map;

    const uint16_t label_len;
    const uint8_t* label;

    // names the cart's natively compiled code for native_cart_load
    const char* native_id;
};


typedef struct GameCart GameCart;
#include "generated/static_game_data.h"
#define SAMPLE_RATE 22050
uint8_t buttons[6] = 	{0, 0, 0, 0, 0, 0};
uint8_t buttons_frame[6] =  {0, 0, 0, 0, 0, 0};

#define SAMPLES_PER_DURATION 183
const uint8_t NOTES_PER_SFX = 32;

struct Spritesheet {
	uint8_t sprite_data[128 * 128]; // 16KB, could be 8 with nibble packing
	uint8_t flags[256];
};
typedef struct Spritesheet Spritesheet;


typedef struct DrawState_s {
	uint8_t     pen_color   ;
	uint8_t     bg_color    ;
	uint8_t     clip_x      ;
	uint8_t     clip_y      ;
	uint8_t     clip_w      ;
	uint8_t     clip_h      ;
	int16_t     camera_x    ;
	int16_t     camera_y    ;
	uint16_t    line_x      ;
	uint16_t    line_y      ;
	uint8_t     cursor_x    ;
	uint8_t     cursor_y    ;
	uint8_t     transparent[16];
} DrawState_t;

DrawState_t DrawState;


DrawState_t drawstate = {
	.pen_color   = 7,
	.bg_color    = 0,
	.clip_x      = 0,
	.clip_y      = 0,
	.clip_w      = SCREEN_WIDTH,
	.clip_h      = SCREEN_HEIGHT,
	.camera_x    = 0,
	.camera_y    = 0,
	.line_x      = 0,
	.line_y      = 0,
	.cursor_x    = 0,
	.cursor_y    = 0,
	.transparent = {0},
};

#define to_rgb565(r, g, b) (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))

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

