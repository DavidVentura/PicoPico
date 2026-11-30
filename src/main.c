#include <inttypes.h>
#include <setjmp.h>
#include <stdbool.h>
#include "engine.c"
#include "native_cart.h"
#if defined(SDL_BACKEND)
#include "sdl_backend.c"
#elif defined(PICO_BACKEND)
#include "pico_backend.c"
#elif defined(RAWDRAW_BACKEND)
#include "rawdraw_backend.c"
#elif defined(TEST_BACKEND)
#include "test_backend.c"
#elif defined(ESP_BACKEND)
//#include "esp/backend.c"
#elif defined(__3DS__)
#include "3ds_backend.c"
#endif

int16_t drawMenu() {
    int16_t highlighted = 0;
    uint16_t cartCount = cart_count();
    uint8_t cartsToShow = 3;
    bool changed = true;
    uint8_t first, last = 0;
    delay(10);
    while(!wants_to_quit) {
        // carts were installed or removed: the list starts over
        if (cart_catalogue_changed()) {
            assert(cart_catalogue_init());
            cartCount = cart_count();
            highlighted = 0;
            changed = true;
        }
        if (cartCount == 0) {
            if (changed) {
                gfx_cls(original_palette[0]);
                _print("no carts installed", 18, 10, 60, 7);
                changed = false;
            }
            flip();
            continue;
        }

        if (buttons_frame[BTN_IDX_DOWN]) {
            highlighted = (highlighted + 1) % cartCount;
            changed = true;
        }

        if (buttons_frame[BTN_IDX_UP]) {
             highlighted = highlighted == 0 ? cartCount - 1 : highlighted - 1;
             changed = true;
        }

        if(changed) {
            const GameCart* shown = cart_at(highlighted);
            if (shown->section_len[CART_LABEL] > 0) {
                cart_section_read(shown, CART_LABEL, 0, graphics.label.sprite_data, sizeof(graphics.label.sprite_data) / 2);
                unpack_pixels_in_place(graphics.label.sprite_data, sizeof(graphics.label.sprite_data) / 2);
            } else {
                // dark blue where a cart has no label
                memset(&graphics.label.sprite_data, 1, sizeof(graphics.label.sprite_data));
            }
            gfx_cls(original_palette[0]);
            drawHud();
            //render_stretched(&graphics.label, 0, 0, 128, 128, 32, 0, 64, 64);
            render_stretched(&graphics.label, 0, 0, 127, 127, 16, 0, 96, 96, false, false);
            //_render(&graphics.label, 0, 0, 0, 0, -1, false, false, 128, 128);
            first = MAX(0, highlighted - cartsToShow/2);
            last = MIN(cartsToShow, cartCount);
            for(uint8_t i=0; i<last; i++) {
                uint16_t idx = i+first;
                if (idx >= cartCount) break;
                const GameCart* cart = cart_at(idx);
                // carts built for another firmware's console API are listed greyed out, and don't start
                uint8_t color = !cart->runnable ? 5 : highlighted == idx ? 9 : 7;
                _print(cart->name, strlen(cart->name), 10, 100+i*7, color);
            }
            changed = false;
        }

        if ((buttons[4] || buttons[5]) && cart_at(highlighted)->runnable) {
            return highlighted;
        }

		flip();
    }
    return -1;
}

// How a running cart ends early: run() starts it over, the pause menu's exit returns to the cart menu.
// Either comes from deep inside the cart's code, so it jumps back to the main loop; the cart's call stack is
// abandoned, which the runtime reset that follows makes harmless.
static jmp_buf cart_end_jump;

_Noreturn void cart_end(CartEnd how) {
    longjmp(cart_end_jump, how);
}

// the cart the handoff names, from scratch as pico-8 starts one: a clean machine, the cart's data, its
// top-level code and _init
static bool cart_start(void) {
    const GameCart* cart = handoff.cart;
    engine_reset_cart();
    // the press that picked the cart
    input_ignore_held();
    printf("Parsing cart %s\n", cart->name);
    cartParser(cart);
    audio_set_active(true);
    if (!native_cart_load(cart)) return false;
    // call _init first, in case _update / _draw are defined then
    if (native_cart_has(CART_INIT)) native_cart_call(CART_INIT);
    return true;
}

static void cart_stop(void) {
    cartdata_flush();
    cartdata_close();
    audio_set_active(false);
    native_cart_unload();
    // the menu draws with the engine too, and mustn't inherit the cart's camera or palette
    engine_reset_cart();
}

static void play_frames(void) {
    bool call_update = native_cart_has(CART_UPDATE);
    bool call_update60 = native_cart_has(CART_UPDATE60);
    bool call_draw = native_cart_has(CART_DRAW);


	if (call_update) {
		fps = 30;
		ms_delay = 1000 / fps;
	} else if (call_update60) {
		fps = 60;
		ms_delay = 1000 / fps;
	} else {
		fps = 0;
		ms_delay = 0;
	}
    uint32_t update_start_time;
    uint32_t draw_start_time;

    uint32_t update_end_time;
    uint32_t draw_end_time;

    bool skip_next_render = false;
    uint16_t frame_count = 0;
    suspended = false;
    while (!wants_to_quit) {
		if(suspended) {
			delay(50);
			continue;
		}
#ifdef ESP_BACKEND
        int64_t frame_start_us = esp_timer_get_time();
#endif
        update_start_time = now();
        (void)update_start_time;
        (void)update_end_time; // logging is conditional, this makes the unused warning go away
        if (call_update) native_cart_call(CART_UPDATE);
        if (call_update60) native_cart_call(CART_UPDATE60);
        update_end_time = now();

#ifdef ESP_BACKEND
        int64_t draw_start_us = esp_timer_get_time();
#endif
        draw_start_time = now();
        if (call_draw && !skip_next_render) native_cart_call(CART_DRAW);
        draw_end_time = now();
#ifdef ESP_BACKEND
        int64_t draw_end_us = esp_timer_get_time();
#endif

        if (draw_end_time - draw_start_time > ms_delay)
            skip_next_render = true;
        else
            skip_next_render = false;


        // printf("FE %d, FS %d, UE %d, US %d, DE %d, DS %d\n",frame_end_time, frame_start_time, update_end_time, update_start_time, draw_end_time, draw_start_time);
        // printf("Frame: %03d [U: %d, D: %03d], Remaining: %d\n", frame_end_time - frame_start_time, update_end_time - update_start_time, draw_end_time - draw_start_time, delta);
        frame_count++;
        if ((frame_count % 150) == 0) { // ~5s
            drawHud();
            draw_hud();
        }
		flip();
#ifdef ESP_BACKEND
        // flip() is mostly waiting for the next frame, which is the time left over
        debug_console_frame(draw_start_us - frame_start_us, draw_end_us - draw_start_us, esp_timer_get_time() - draw_end_us);
#endif
    }

}

int pico8_main() {
    bootup_time = now();
    if( !init_video() )
    {
        printf( "Failed to initialize video!\n" );
        return 1;
    }
    uint32_t init_done = now();
    printf("initializing video took %" PRIu32 "ms\n", init_done-bootup_time);

    if( !init_audio() )
    {
        printf( "Failed to initialize audio!\n" );
        return 1;
    }
    if (!init_storage()) {
        printf("Failed to initialize storage!\n");
        return 1;
    }
    settings_load();
    if (!cart_catalogue_init()) {
        printf("No cart store!\n");
        return 1;
    }

    engine_init();
    init_done = now();
    printf("initializing engine took %" PRIu32 "ms\n", init_done-bootup_time);
    bootup_time = now();


    init_done = now();
    printf("initializing took %" PRIu32 "ms\n", init_done-bootup_time);


    while (!wants_to_quit) {
        int16_t game = drawMenu();
        if (game < 0) break;
        handoff_select(cart_at(game));
        // run(), load() and leaving through the pause menu come back here
        CartEnd end = (CartEnd)setjmp(cart_end_jump);
        if (end != CART_RUNNING) cart_stop();
        if (end == CART_EXIT) continue;
        bootup_time = now();
        if (!cart_start()) {
            printf("Failed to load the cart!\n");
            return 1;
        }
        printf("Starting took %" PRIu32 "ms\n", now() - bootup_time);
        play_frames();
    }
    video_close();
    return 0;
}
