#ifndef ENGINE
#define ENGINE
#include "data.h"
#include "engine.h"

static bool     wants_to_quit = false;
static uint8_t  fps = 30;
static uint8_t  ms_delay = 33;
static uint32_t frame_start_time;
static uint32_t frame_end_time;

#include "parser.c"
//#include "synth.c"
#include "hud.c"
#include "sfx.c"
#include "cartdata.c"
#include "memory.c"
#include "pico8api.c"
#include "settings.c"
#include "pause_menu.c"
#include "cart_api.c"
#include <string.h>
#include <stdbool.h>


void reset_transparency() {
    memset(drawstate.transparent, 0, sizeof(drawstate.transparent));
    drawstate.transparent[0] = 1;
}

static DrawState_t drawstate_at_boot;

void engine_boot_look(void) {
    drawstate = drawstate_at_boot;
    memcpy(pal_map, orig_pal_map, sizeof(pal_map));
    memcpy(palette, original_palette, sizeof(palette));
    reset_transparency();
}

void engine_reset_cart(void) {
    engine_boot_look();
    pause_menu_forget();
    memset(ram, 0, sizeof(ram));
    memset(upper_ram, 0, 0x10000 - UPPER_RAM_START);
    gfx_cls(0);
    sound_apply((SoundCommand){.kind = SOUND_STOP_ALL_SFX});
    sound_apply((SoundCommand){.kind = SOUND_STOP_MUSIC, .fade_ms = 0});
}

void engine_init() {
    drawstate_at_boot = drawstate;
    upper_ram = calloc(0x10000 - UPPER_RAM_START, 1);
    assert(upper_ram != NULL);
    reset_transparency();

    memset(&fontsheet.sprite_data, 0xFF, sizeof(fontsheet.sprite_data));
    memset(map_data, 0, sizeof(map_data));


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
// Buttons that went to the console's own screens, as bits of buttons[]: the cart doesn't see them until they
// have been let go, so the press that picks a menu entry doesn't also act in what comes next.
static uint8_t buttons_awaiting_release;

void input_ignore_held(void) {
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        if (buttons[i]) buttons_awaiting_release |= 1 << i;
    }
    memset(buttons, 0, sizeof(buttons));
    memset(buttons_frame, 0, sizeof(buttons_frame));
}

static void input_poll(void) {
    cartdata_frame();
    wants_to_quit = handle_input();
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        if (!(buttons_awaiting_release >> i & 1)) continue;
        if (!buttons[i]) {
            buttons_awaiting_release &= ~(1 << i);
            continue;
        }
        buttons[i] = 0;
        buttons_frame[i] = 0;
    }
}

// ends the frame without looking at the pause button, which the pause menu's own frames need
static void frame_present(void) {
    rt_frame_end();
    gfx_flip();
    input_poll();
    uint32_t n = now();

    if (n < frame_end_time) {
		//printf("delaying for %u\n", frame_end_time - n);
        delay(frame_end_time - n);
    }

    frame_start_time = now();
    frame_end_time = frame_start_time + ms_delay;
}

void flip() {
    frame_present();
    pause_menu_poll();
}
#endif

