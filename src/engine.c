#ifndef ENGINE
#define ENGINE
#include "data.h"
#include "engine.h"
#include "parser.c"
//#include "synth.c"
#include "hud.c"
#include "sfx.c"
#include "memory.c"
#include "pico8api.c"
#include "cart_api.c"
#include <string.h>
#include <stdbool.h>


static bool     wants_to_quit = false;
static uint8_t  fps = 30;
static uint8_t  ms_delay = 33;
static uint32_t frame_start_time;
static uint32_t frame_end_time;

void reset_transparency() {
    memset(drawstate.transparent, 0, sizeof(drawstate.transparent));
    drawstate.transparent[0] = 1;
}

void engine_init() {
    upper_ram = calloc(0x10000 - UPPER_RAM_START, 1);
    assert(upper_ram != NULL);
    reset_transparency();

    memset(&fontsheet.sprite_data, 0xFF, sizeof(fontsheet.sprite_data));
    memset(map_data, 0, sizeof(map_data));

    memset(cartdata, 0, sizeof(cartdata));

    printf("Parsing font \n");
    assert(artifacts_font_lua_len <= sizeof(fontsheet.sprite_data));
    memcpy(fontsheet.sprite_data, artifacts_font_lua, artifacts_font_lua_len);
    font_rows_init();

    printf("Parsing HUD \n");
    assert(artifacts_hud_p8_len <= sizeof(hud_sprites.sprite_data));
    memcpy(hud_sprites.sprite_data, artifacts_hud_p8, artifacts_hud_p8_len);
//    init_pink_noise_gen(&osc);
}

static void copy_section(uint8_t* dst, size_t dst_size, const uint8_t* section, uint16_t len) {
	assert(len <= dst_size);
	// a cart without this section has a NULL pointer, which memcpy may not be given even for 0 bytes
	if (len == 0) return;
	memcpy(dst, section, len);
}

void cartParser(GameCart* parsingCart) {
	loaded_cart = parsingCart;
	copy_section(spritesheet.sprite_data, sizeof(spritesheet.sprite_data), parsingCart->gfx, parsingCart->gfx_len);
	copy_section(spritesheet.flags, sizeof(spritesheet.flags), parsingCart->gff, parsingCart->gff_len);
	copy_section(map_data, sizeof(map_data), parsingCart->map, parsingCart->map_len);

	if (parsingCart->gfx_len > (64*128)) { // 64 half-sized lines (128bytes) == 32 256 lines
										   // these are LSB and have to be flipped
		for(uint16_t i=32; i<(parsingCart->gfx_len/256); i++) {
			mapParser(parsingCart->gfx+(i*256), i, map_data);
		}
	}
	sound_load(parsingCart->sound, parsingCart->sound_len);
}
void flip() {
    rt_frame_end();
    gfx_flip();
    wants_to_quit = handle_input();
    uint32_t n = now();

    if (n < frame_end_time) {
		//printf("delaying for %u\n", frame_end_time - n);
        delay(frame_end_time - n);
    }

    frame_start_time = now();
    frame_end_time = frame_start_time + ms_delay;
}
#endif

