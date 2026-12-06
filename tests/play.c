#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "src/main.c"
#include "src/screenshot.c"
#include "src/game_stack.c"
#include "random_input.h"

// Plays one statically linked cart headless, as scripted on the command line, and saves screenshots.
//
//   play_<cart> [--frames N] [--press FRAME:BUTTONS[:HOLD]]... [--shot FRAME:FILE.png]... [--scale S] [--random]
//               [--wav FILE.wav] [--launcher] [--heap-use]
//
// A frame is one flip(), whether from the harness loop or a cart's own flip() loop. BUTTONS is any of
// l r u d (d-pad), o (O / z) and x (X / x); they are held for HOLD frames, 1 by default. --random adds the
// input test_native_cart plays with, to look at what it runs into. --wav records the sound, as mixed for the
// backends, 16-bit mono at SAMPLE_RATE. --launcher starts at the console's menu, listing every cart the harness
// has, plays the one picked there, and goes back to the menu when the game exits. --heap-use
// prints what the runtime's pools and the heap handed out (rt_debug_heap_use) after each cart's _init and at the end.

#define MAX_EVENTS 256
static const char BUTTON_KEYS[BUTTON_COUNT] = {'l', 'r', 'u', 'd', 'o', 'x', 'p'};

typedef struct {
    uint32_t frame;
    uint32_t hold;
    uint8_t buttons;  // bit i is buttons[i]
} Press;

typedef struct {
    uint32_t frame;
    const char* path;
} Shot;

typedef enum { START_AT_CART, START_AT_LAUNCHER } Start;

typedef struct {
    uint32_t frames;
    Start start;
    uint8_t scale;
    Press presses[MAX_EVENTS];
    uint16_t press_count;
    Shot shots[MAX_EVENTS];
    uint16_t shot_count;
    bool random;
    bool heap_use;
    const char* wav;
} Script;

static Script script = {.frames = 300, .scale = 4};
static uint32_t frame;

static void usage_error(const char* what, const char* arg) {
    fprintf(stderr, "%s: %s\nusage: play [--frames N] [--press FRAME:BUTTONS[:HOLD]]... [--shot FRAME:FILE.png]... [--scale S] [--random] [--wav FILE] [--launcher] [--heap-use]\n", what, arg);
    exit(2);
}

static uint32_t parse_uint(const char* s, const char** end, const char* arg) {
    errno = 0;
    char* e;
    unsigned long v = strtoul(s, &e, 10);
    if (e == s || errno != 0 || v > UINT32_MAX) usage_error("expected a number", arg);
    *end = e;
    return (uint32_t)v;
}

static Press parse_press(const char* arg) {
    const char* p;
    Press press = {.frame = parse_uint(arg, &p, arg), .hold = 1};
    if (*p++ != ':') usage_error("expected FRAME:BUTTONS", arg);
    for (; *p && *p != ':'; p++) {
        const char* key = memchr(BUTTON_KEYS, *p, sizeof(BUTTON_KEYS));
        if (key == NULL) usage_error("unknown button (use l r u d o x)", arg);
        press.buttons |= 1 << (key - BUTTON_KEYS);
    }
    if (press.buttons == 0) usage_error("no buttons", arg);
    if (*p == ':') {
        press.hold = parse_uint(p + 1, &p, arg);
        if (*p != '\0' || press.hold == 0) usage_error("bad HOLD", arg);
    }
    return press;
}

static Shot parse_shot(const char* arg) {
    const char* p;
    Shot shot = {.frame = parse_uint(arg, &p, arg)};
    if (*p != ':' || p[1] == '\0') usage_error("expected FRAME:FILE", arg);
    shot.path = p + 1;
    return shot;
}

static void parse_args(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--random") == 0) {
            script.random = true;
            continue;
        }
        if (strcmp(argv[i], "--heap-use") == 0) {
            script.heap_use = true;
            continue;
        }
        if (strcmp(argv[i], "--launcher") == 0) {
            script.start = START_AT_LAUNCHER;
            continue;
        }
        if (i + 1 >= argc) usage_error("missing value for", argv[i]);
        const char* opt = argv[i];
        const char* value = argv[++i];
        const char* end;
        if (strcmp(opt, "--frames") == 0) {
            script.frames = parse_uint(value, &end, value);
        } else if (strcmp(opt, "--scale") == 0) {
            uint32_t scale = parse_uint(value, &end, value);
            if (scale == 0 || scale > 16) usage_error("scale must be 1..16", value);
            script.scale = scale;
        } else if (strcmp(opt, "--press") == 0) {
            if (script.press_count == MAX_EVENTS) usage_error("too many presses", value);
            script.presses[script.press_count++] = parse_press(value);
        } else if (strcmp(opt, "--wav") == 0) {
            script.wav = value;
        } else if (strcmp(opt, "--shot") == 0) {
            if (script.shot_count == MAX_EVENTS) usage_error("too many shots", value);
            script.shots[script.shot_count++] = parse_shot(value);
        } else {
            usage_error("unknown option", opt);
        }
    }
}

// ---- sound recording ----

static FILE* wav_file;
static uint32_t wav_samples;

static void put_le(uint32_t v, uint8_t bytes) {
    for (uint8_t i = 0; i < bytes; i++) fputc((v >> (8 * i)) & 0xff, wav_file);
}

static void wav_header(uint32_t samples) {
    const uint32_t data_bytes = samples * sizeof(int16_t);
    fwrite("RIFF", 1, 4, wav_file);
    put_le(36 + data_bytes, 4);
    fwrite("WAVEfmt ", 1, 8, wav_file);
    put_le(16, 4);                  // fmt chunk size
    put_le(1, 2);                   // PCM
    put_le(1, 2);                   // mono
    put_le(SAMPLE_RATE, 4);
    put_le(SAMPLE_RATE * sizeof(int16_t), 4);
    put_le(sizeof(int16_t), 2);
    put_le(16, 2);
    fwrite("data", 1, 4, wav_file);
    put_le(data_bytes, 4);
}

static void wav_write(const int16_t* samples, uint16_t count) {
    for (uint16_t i = 0; i < count; i++) put_le((uint16_t)samples[i], 2);
    wav_samples += count;
}

// runs are ended by exit() from wherever the last frame is, so the sizes are filled in on the way out
static void wav_close(void) {
    fseek(wav_file, 0, SEEK_SET);
    wav_header(wav_samples);
    fclose(wav_file);
    printf("saved %s: %u samples\n", script.wav, wav_samples);
}

static void wav_open(const char* path) {
    wav_file = fopen(path, "wb");
    if (wav_file == NULL) usage_error("can't write", path);
    wav_header(0);
    sound_sink = wav_write;
    atexit(wav_close);
}

// ---- backend hooks the test backend leaves to the harness ----

void gfx_flip() {
    for (uint16_t i = 0; i < script.shot_count; i++) {
        if (script.shots[i].frame != frame) continue;
        save_screenshot(script.shots[i].path, script.scale);
        printf("frame %u: saved %s\n", frame, script.shots[i].path);
    }
}

bool handle_input() {
    uint8_t previous[BUTTON_COUNT];
    memcpy(previous, buttons, sizeof(previous));
    memset(buttons, 0, sizeof(buttons));
    if (script.random) {
        // test_native_cart counts polls from 1
        random_input(frame + 1, buttons);
    }
    for (uint16_t i = 0; i < script.press_count; i++) {
        const Press* p = &script.presses[i];
        if (frame < p->frame || frame >= p->frame + p->hold) continue;
        for (uint8_t b = 0; b < BUTTON_COUNT; b++) {
            if (p->buttons & (1 << b)) buttons[b] = 1;
        }
    }
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        buttons_frame[i] = buttons[i] && !previous[i];
    }
    frame++;
    // carts with their own flip() loops end here too
    if (frame > script.frames) {
        if (script.heap_use) {
            printf("heap use at the end:\n");
            rt_debug_heap_use();
        }
        printf("played %u frames\n", script.frames);
        exit(0);
    }
    return false;
}

static const GameCart* find_cart(const char* id) {
    assert(cart_catalogue_init());
    for (uint16_t i = 0; i < cart_count(); i++) {
        if (strcmp(cart_at(i)->id, id) == 0) return cart_at(i);
    }
    printf("cart %s is not in the game data\n", id);
    abort();
}

static int play(void) {
    engine_init();
    settings_load();
    const GameCart* cart = find_cart(CART_ID);
    if (script.start == START_AT_LAUNCHER) cart = cart_at(launcher_run(NULL));
    // run() and load() come back here and start a cart; the frames keep counting
    handoff_select(cart);
    CartEnd end = (CartEnd)setjmp(cart_end_jump);
    if (end != CART_RUNNING) cart_stop();
    // leaving for the console's menu goes back to it when the run started there, and otherwise starts the cart
    // over
    if (end == CART_EXIT && script.start == START_AT_LAUNCHER) {
        GameId played = game_id_of(handoff.cart);
        handoff_select(cart_at(launcher_run(&played)));
    } else if (end == CART_EXIT) {
        handoff_select(cart);
    }
    // flip() paces frames with the backend clock, which in tests only advances by these delays. Top-level code
    // that loops on flip() runs at 30fps, like pico-8.
    fps = 30;
    ms_delay = 1000 / fps;
    assert(cart_start().started);
    if (script.heap_use) {
        printf("heap use after %s's _init:\n", handoff.cart->id);
        rt_debug_heap_use();
    }

    bool update = native_cart_has(CART_UPDATE), update60 = native_cart_has(CART_UPDATE60);
    fps = update60 ? 60 : 30;
    ms_delay = 1000 / fps;
    while (true) {
        cart_clock_main_loop_frame(fps);
        if (update) native_cart_call(CART_UPDATE);
        if (update60) native_cart_call(CART_UPDATE60);
        if (native_cart_has(CART_DRAW)) native_cart_call(CART_DRAW);
        flip();
    }
}

int main(int argc, char** argv) {
    parse_args(argc, argv);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (script.wav != NULL) wav_open(script.wav);
    return game_stack_run(play);
}
