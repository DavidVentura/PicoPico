#include <inttypes.h>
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
    int8_t highlighted = 0;
    uint8_t cartCount = sizeof(carts)/sizeof(GameCart*);
    uint8_t cartsToShow = 3;
    bool changed = true;
    uint8_t first, last = 0;
    delay(10);
    while(!wants_to_quit) {

        if (buttons_frame[BTN_IDX_DOWN]) {
            highlighted = (highlighted + 1) % cartCount;
            changed = true;
        }

        if (buttons_frame[BTN_IDX_UP]) {
             highlighted = highlighted == 0 ? cartCount - 1 : highlighted - 1;
             changed = true;
        }

        if(changed) {
            if (carts[highlighted]->label_len) {
                memcpy(&label.sprite_data, carts[highlighted]->label, carts[highlighted]->label_len);
            } else {
                // dark blue where a cart has no label
                memset(&label.sprite_data, 1, sizeof(label.sprite_data));
            }
            gfx_cls(original_palette[0]);
            drawHud();
            //render_stretched(&label, 0, 0, 128, 128, 32, 0, 64, 64);
            render_stretched(&label, 0, 0, 127, 127, 16, 0, 96, 96, false, false);
            //_render(&label, 0, 0, 0, 0, -1, false, false, 128, 128);
            first = MAX(0, highlighted - cartsToShow/2);
            last = MIN(cartsToShow, cartCount);
            for(uint8_t i=0; i<last; i++) {
                uint8_t idx = i+first;
                if (idx >= cartCount) break;
                _print(carts[idx]->name, carts[idx]->name_len, 10, 100+i*7, highlighted == idx ? 9 : 7);
            }
            changed = false;
        }

        if (buttons[4] || buttons[5]) {
            return highlighted;
        }

		flip();
    }
    return -1;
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

    engine_init();
    init_done = now();
    printf("initializing engine took %" PRIu32 "ms\n", init_done-bootup_time);
    bootup_time = now();


    init_done = now();
    printf("initializing took %" PRIu32 "ms\n", init_done-bootup_time);


    //int16_t game = 0; // FIXME drawMenu();
    int16_t game = drawMenu();
    if (game < 0) {
        video_close();
        return 1;
    }
    gfx_cls(original_palette[0]);
    memset(buttons, 0, sizeof(buttons));
    delay(10);

    bootup_time = now();
    GameCart* cart = carts[game];
    printf("Parsing cart %s\n", cart->name);
    cartParser(cart);

    if (!native_cart_load(cart->native_id)) {
        printf("Failed to load the cart!\n");
        return 1;
    }
    init_done = now();
    printf("Starting took %" PRIu32 "ms\n", init_done-bootup_time);

    // call _init first, in case _update / _draw are defined then
    if (native_cart_has(CART_INIT)) native_cart_call(CART_INIT);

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

    video_close();
    return 0;
}
