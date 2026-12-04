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
// the store screens, where the console has a network and a cart store; HOST_STORE is a PC's
#if defined(HOST_STORE)
#include "network_host.c"
#include "cart_store_host.c"
#include "catalogue.c"
#include "store.c"
#elif !defined(ESP_BACKEND)
#include "store_none.c"
#endif

#include "launcher.c"
#include "frame_report.c"

static void frame_report(const FrameWindow* window) {
    char lines[640];
    frame_window_format(window, lines, sizeof(lines));
    fputs(lines, stdout);
#ifdef ESP_BACKEND
    debug_console_frame(window);
#endif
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
    engine_reset_cart(handoff.memory);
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
    // the menu draws with the engine too, and mustn't inherit the cart's camera or palette; memory stays for a cart
    // load() starts, and the next start clears it otherwise
    engine_reset_cart(MEMORY_KEPT);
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
    uint32_t draw_start_time;
    uint32_t draw_end_time;

    bool skip_next_render = false;
    uint16_t frame_count = 0;
    FrameWindow window = frame_window_start(fps);
    suspended = false;
    while (!wants_to_quit) {
		if(suspended) {
			delay(50);
            // a window spanning the suspension would count it as frame time
            window = frame_window_start(fps);
			continue;
		}
        // read once a frame, so each frame is timed whole or not at all
        FrameTiming timing = frame_timing();
        FrameStamps stamps = {0};
        if (timing == FRAME_TIMING_ON) stamps.start = task_time();
        if (call_update) native_cart_call(CART_UPDATE);
        if (call_update60) native_cart_call(CART_UPDATE60);
        if (timing == FRAME_TIMING_ON) stamps.updated = task_time();

        draw_start_time = now();
        stamps.draw = !call_draw ? DRAW_ABSENT : skip_next_render ? DRAW_SKIPPED : DRAW_RAN;
        if (stamps.draw == DRAW_RAN) native_cart_call(CART_DRAW);
        draw_end_time = now();
        if (timing == FRAME_TIMING_ON) stamps.drawn = task_time();

        if (draw_end_time - draw_start_time > ms_delay)
            skip_next_render = true;
        else
            skip_next_render = false;


        // printf("FE %d, FS %d, UE %d, US %d, DE %d, DS %d\n",frame_end_time, frame_start_time, update_end_time, update_start_time, draw_end_time, draw_start_time);
        // printf("Frame: %03d [U: %d, D: %03d], Remaining: %d\n", frame_end_time - frame_start_time, update_end_time - update_start_time, draw_end_time - draw_start_time, delta);
        frame_count++;
        if ((frame_count % 150) == 0) { // ~5s
            drawHud();
        }
		flip();
        if (timing == FRAME_TIMING_OFF) {
            window = frame_window_start(fps);
            continue;
        }
        stamps.flipped = task_time();
        window = frame_window_add(window, stamps);
        if (window.frames < FRAME_WINDOW_FRAMES) continue;
        frame_report(&window);
        window = frame_window_start(fps);
    }

}

int pico8_main() {
    bootup_time = now();
    if (!init_platform()) {
        printf("Failed to initialize the platform!\n");
        return 1;
    }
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
        int16_t game = launcher_run();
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
