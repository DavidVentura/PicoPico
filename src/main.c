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
#elif defined(THREEDS_BACKEND)
#include "3ds_backend.c"
#endif
// the store screens, where the console has a network and a cart store; HOST_STORE is a PC's, and the 3DS keeps its
// carts the same way, on its SD card
#if defined(HOST_STORE)
#include "network_host.c"
#include "cart_store_host.c"
#include "catalogue.c"
#include "store.c"
#elif defined(ANDROID_BACKEND)
#include "android_network.c"
#include "cart_store_host.c"
#include "catalogue.c"
#include "store.c"
#elif defined(THREEDS_BACKEND)
#include "3ds_network.c"
#include "cart_store_host.c"
#include "catalogue.c"
#include "store.c"
#elif !defined(ESP_BACKEND)
#include "store_none.c"
#endif

#include "launcher.c"
#include "frame_report.c"

static void frame_report(const FrameWindow* window) {
#ifdef ESP_BACKEND
    // printed from another task: writing to the UART would hold this one for as long as the lines take to send,
    // which the frames after it would count
    debug_console_frame(window);
#else
    char lines[640];
    frame_window_format(window, lines, sizeof(lines));
    fputs(lines, stdout);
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
// how long starting took, in ms, by step; loading a cart from another freezes the screen for all of it
typedef struct {
    bool started;
    uint32_t data_ms, code_ms, init_ms;
} CartStart;

static CartStart cart_start(void) {
    const GameCart* cart = handoff.cart;
    uint32_t t0 = now();
    engine_reset_cart(handoff.memory);
    // the press that picked the cart
    input_ignore_held();
    printf("Parsing cart %s\n", cart->name);
    cartParser(cart);
    audio_set_active(true);
    cart_clock_start();
    uint32_t t1 = now();
    // mapping its code runs its top-level code too
    if (!native_cart_load(cart)) return (CartStart){.started = false};
    uint32_t t2 = now();
    // call _init first, in case _update / _draw are defined then
    if (native_cart_has(CART_INIT)) native_cart_call(CART_INIT);
#if defined(ESP_BACKEND)
    profile_cart_started();
#endif
    return (CartStart){.started = true, .data_ms = t1 - t0, .code_ms = t2 - t1, .init_ms = now() - t2};
}

// Loading a cart freezes the screen for a moment, which pico-8 marks with a word in the corner over the last frame.
static void loading_badge_show(void) {
    engine_presented_look();
    ConsoleBox badge = console_badge("loading");
    console_area_set((ConsoleArea){badge.x, badge.y, badge.x + badge.width, badge.y + badge.height});
    gfx_flip();
    console_area_set((ConsoleArea){0});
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

// pico-8's main loop picks its rate once, after _init: 60 a second for a cart with _update60 then, whatever else it
// has, and 30 for one with only _update or _draw. Which callbacks a pass calls it looks up every pass, as a cart may
// define them as it goes, like a title whose first _update sets _draw.
typedef enum { MAIN_LOOP_ABSENT, MAIN_LOOP_30, MAIN_LOOP_60 } MainLoopRate;

static MainLoopRate main_loop_rate(void) {
    if (native_cart_has(CART_UPDATE60)) return MAIN_LOOP_60;
    if (native_cart_has(CART_UPDATE) || native_cart_has(CART_DRAW)) return MAIN_LOOP_30;
    return MAIN_LOOP_ABSENT;
}

static uint8_t main_loop_fps(MainLoopRate rate) {
    assert(rate != MAIN_LOOP_ABSENT);
    return rate == MAIN_LOOP_60 ? 60 : 30;
}

// a pass's updates, each moving time() on by its share of a second
static void main_loop_update(MainLoopRate rate) {
    if (rate == MAIN_LOOP_60) {
        cart_clock_main_loop_frame(60);
        // called whether or not the cart has since cleared it, which is pico-8's runtime error too
        native_cart_call(CART_UPDATE60);
        return;
    }
    if (native_cart_has(CART_UPDATE60)) {
        // an _update60 that appears in a loop running at 30 replaces _update, run twice to keep its 60 a second;
        // pico-8 calls the second even when the first cleared it
        cart_clock_main_loop_frame(60);
        native_cart_call(CART_UPDATE60);
        cart_clock_main_loop_frame(60);
        native_cart_call(CART_UPDATE60);
        return;
    }
    cart_clock_main_loop_frame(30);
    if (native_cart_has(CART_UPDATE)) native_cart_call(CART_UPDATE);
}

static DrawOutcome main_loop_draw(DrawOutcome wanted) {
    assert(wanted != DRAW_ABSENT);
    if (!native_cart_has(CART_DRAW)) return DRAW_ABSENT;
    if (wanted == DRAW_RAN) native_cart_call(CART_DRAW);
    return wanted;
}

static void play_frames(void) {
    MainLoopRate rate = main_loop_rate();
    // a program with no main loop has ended once its top-level code and _init have run
    if (rate == MAIN_LOOP_ABSENT) stop_screen_run();


    // the main loop sets its own rate over any _set_fps before it, as pico-8's does
    frame_rate_set(main_loop_fps(rate));
    // never two skipped in a row, so a cart far over its budget still draws every other frame
    DrawOutcome last_draw = DRAW_RAN;
    frame_deadline = now();
    uint16_t frame_count = 0;
    // the rate the HUD last showed, so it's redrawn when the rate changes; -1 draws it on the first frame
    int16_t hud_rate = -1;
    FrameWindow window = frame_window_start(fps);
    suspended = false;
    while (!wants_to_quit) {
		if(suspended) {
			delay(50);
            // a window spanning the suspension would count it as frame time
            window = frame_window_start(fps);
            frame_deadline = now();
			continue;
		}
        // read once a frame, so each frame is timed whole or not at all
        FrameTiming timing = frame_timing();
        FrameStamps stamps = {0};
        if (timing == FRAME_TIMING_ON) stamps.start = task_time();
        main_loop_update(rate);
        if (timing == FRAME_TIMING_ON) stamps.updated = task_time();

        bool skip = frame_pace == FRAME_BEHIND && last_draw == DRAW_RAN;
        stamps.draw = main_loop_draw(skip ? DRAW_SKIPPED : DRAW_RAN);
        last_draw = stamps.draw;
        if (timing == FRAME_TIMING_ON) stamps.drawn = task_time();


        // printf("FE %d, FS %d, UE %d, US %d, DE %d, DS %d\n",frame_end_time, frame_start_time, update_end_time, update_start_time, draw_end_time, draw_start_time);
        // printf("Frame: %03d [U: %d, D: %03d], Remaining: %d\n", frame_end_time - frame_start_time, update_end_time - update_start_time, draw_end_time - draw_start_time, delta);
        frame_count++;
        // the frame rate changes once a second, and the clock and battery beside it are fine at that pace too
        if (shown_rate.rate != hud_rate || (frame_count % 150) == 0) {
            hud_rate = shown_rate.rate;
            drawHud(HUD_RATE_SHOWN);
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


    // the menu opens at the top, and after a game at that game
    GameId played;
    const GameId* shown = NULL;
    while (!wants_to_quit) {
        int16_t game = launcher_run(shown);
        if (game < 0) break;
        handoff_select(cart_at(game));
        // run(), load() and leaving through the pause menu come back here
        CartEnd end = (CartEnd)setjmp(cart_end_jump);
        if (end == CART_LOAD) loading_badge_show();
#if defined(ESP_BACKEND)
        profile_cart_starting();
#endif
        uint32_t stop_started = now();
        if (end != CART_RUNNING) cart_stop();
        // the game running at the end, which a host's request may have changed from the one picked
        if (end == CART_EXIT) {
#if defined(ESP_BACKEND)
            cpu_clock_use(CPU_CLOCK_MENU);
#endif
            played = game_id_of(handoff.cart);
            shown = &played;
            continue;
        }
        uint32_t stop_ms = now() - stop_started;
        bootup_time = now();
#if defined(ESP_BACKEND)
        cpu_clock_use(CPU_CLOCK_GAME);
#endif
        CartStart start = cart_start();
        if (!start.started) {
            printf("Failed to load the cart!\n");
            return 1;
        }
        printf("Starting took %" PRIu32 "ms: stopping the last cart %" PRIu32 ", its data %" PRIu32
               ", code and top-level %" PRIu32 ", _init %" PRIu32 "\n",
               now() - bootup_time + stop_ms, stop_ms, start.data_ms, start.code_ms, start.init_ms);
        play_frames();
    }
    video_close();
    return 0;
}
