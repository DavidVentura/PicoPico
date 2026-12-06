#ifndef ENGINE
#define ENGINE
#include "data.h"
#include "engine.h"

static bool     wants_to_quit = false;
static uint8_t  fps = 30;
static uint8_t  ms_delay = 33;
static uint32_t frame_start_time;
static uint32_t frame_deadline;
typedef enum { FRAME_ON_TIME, FRAME_BEHIND } FramePace;
// whether the frame that just ended left the cart a whole frame behind, which the next draw is skipped to make up
static FramePace frame_pace = FRAME_ON_TIME;

//#include "synth.c"
#include "hud.c"
#include "sfx.c"
#include "cartdata.c"
#include "memory.c"
#include "pico8api.c"
#include "settings.c"
#include "handoff.c"
#include "console_menu.c"
#include "pause_menu.c"
#include "cart_api.c"
#include <string.h>
#include <stdbool.h>


void reset_transparency() {
    memset(drawstate.transparent, 0, sizeof(drawstate.transparent));
    drawstate.transparent[0] = 1;
    draw_colors_changes++;
}

static DrawState_t drawstate_at_boot;

// each color and a darker shade, as pico-8 boots with them
static const uint8_t SECONDARY_PALETTE_AT_BOOT[16] = {0x00, 0x01, 0x12, 0x13, 0x24, 0x15, 0xd6, 0x67,
                                                      0x48, 0x49, 0x9a, 0x3b, 0xdc, 0x5d, 0x8e, 0xef};

void secondary_palette_reset(void) {
    memcpy(&ram[SECONDARY_PALETTE - 0x4300], SECONDARY_PALETTE_AT_BOOT, sizeof(SECONDARY_PALETTE_AT_BOOT));
}

void palettes_reset(void) {
    memcpy(pal_map, orig_pal_map, sizeof(pal_map));
    draw_colors_changes++;
    for (uint8_t i = 0; i < 16; i++) screen_color_set(i, i);
    secondary_palette_reset();
    reset_transparency();
}

void engine_boot_look(void) {
    drawstate = drawstate_at_boot;
    draw_target = frontbuffer;
    palettes_reset();
}

// for the console drawing over a cart's frame: it draws as at boot, while the frame keeps the cart's screen palette
void engine_console_look(void) {
    uint8_t shown[16];
    memcpy(shown, screen_palette, sizeof(shown));
    engine_boot_look();
    for (uint8_t i = 0; i < 16; i++) screen_color_set(i, shown[i]);
}

// the registers at 0x5f20-0x5f7f this engine keeps in memory, as pico-8 boots with them: zero but for where the
// sprite sheet, screen and map are placed, the map's width and the bitplane mask
static void memory_registers_boot(void) {
    memset(&ram[0x5f20 - 0x4300], 0, 0x60);
    secondary_palette_reset();
    *ram_byte(0x5f54) = 0x00;
    *ram_byte(SCREEN_ADDR_REGISTER) = 0x60;
    set_draw_target(0x60);
    *ram_byte(0x5f56) = 0x20;
    *ram_byte(0x5f57) = 0x80;
    *ram_byte(0x5f5e) = 0xff;
}

// reset(): pico-8 sets its draw state back to how it boots, all but the print cursor and 0x5f24
void draw_state_reset(void) {
    uint8_t cursor_x = drawstate.cursor_x, cursor_y = drawstate.cursor_y;
    uint8_t kept = ram[0x5f24 - 0x4300];
    drawstate = drawstate_at_boot;
    drawstate.cursor_x = cursor_x;
    drawstate.cursor_y = cursor_y;
    palettes_reset();
    memory_registers_boot();
    ram[0x5f24 - 0x4300] = kept;
}

#define DEVKIT_REGISTER 0x5f2d

// With the devkit on (0x5f2d bit 0x1) the console has no mouse to give, so the d-pad moves a pointer and O and X
// are its left and right buttons, which btn() then doesn't see. The bit also turns on the keyboard, and carts set
// it for that alone while still playing with btn(), as pico-8 lets them; so the pointer takes the buttons only
// once the cart has read the mouse with the devkit on, and keeps them until the next cart. The position is kept
// in half pixels so a 60fps frame moves it half as far as a 30fps one; holding a direction speeds it up.
typedef struct {
    int16_t x2, y2;
    uint8_t buttons;
    uint16_t held;
    bool read_by_cart;
} Pointer;

static const Pointer POINTER_AT_START = {.x2 = 128, .y2 = 128};
static Pointer pointer = POINTER_AT_START;

void engine_reset_cart(StartingMemory memory) {
    engine_boot_look();
    pause_menu_forget();
    if (memory == MEMORY_CLEARED) {
        memset(ram, 0, sizeof(ram));
        memset(upper_ram, 0, 0x10000 - UPPER_RAM_START);
        gfx_cls(0);
    }
    memory_registers_boot();
    pointer = POINTER_AT_START;
    sound_apply((SoundCommand){.kind = SOUND_STOP_ALL_SFX});
    sound_apply((SoundCommand){.kind = SOUND_STOP_MUSIC, .fade_ms = 0});
}

void engine_init() {
    drawstate_at_boot = drawstate;
    upper_ram = calloc(0x10000 - UPPER_RAM_START, 1);
    assert(upper_ram != NULL);
    reset_transparency();

    memset(map_data, 0, sizeof(map_data));


    printf("Parsing font \n");
    font_rows_init();

    printf("Parsing HUD \n");
//    init_pink_noise_gen(&osc);
}

// Pixels stored two to a byte, the left one in the low nibble, spread to a byte each as the engine keeps them.
// The packed bytes are at the start of buf, and the last are spread first, so none is overwritten unread.
void unpack_pixels_in_place(uint8_t* buf, uint16_t packed_len) {
    for (uint16_t i = packed_len; i-- > 0;) {
        uint8_t two = buf[i];
        buf[i * 2] = two & 0x0f;
        buf[i * 2 + 1] = two >> 4;
    }
}

void cartParser(const GameCart* parsingCart) {
	loaded_cart = parsingCart;
	_Static_assert(sizeof(graphics.game.sprite_data) == 2 * 0x2000, "the sheet holds the cart's 8KB of sprites unpacked");
	cart_section_read(parsingCart, CART_GFX, 0, graphics.game.sprite_data, 0x2000);
	// the map's bottom half is the sprite sheet's: the same bytes, from 0x1000
	cart_section_read(parsingCart, CART_MAP, 0, map_data, sizeof(map_data));
	unpack_pixels_in_place(graphics.game.sprite_data, 0x2000);
	cart_section_read(parsingCart, CART_GFF, 0, graphics.game.flags, sizeof(graphics.game.flags));
	sound_load(parsingCart);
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

static InputOwner input_owner = INPUT_CART;

void input_owner_set(InputOwner owner) {
    input_owner = owner;
}

static bool devkit_on(void) {
    return input_owner == INPUT_CART && (ram[DEVKIT_REGISTER - 0x4300] & 0x1);
}

static bool pointer_active(void) {
    return devkit_on() && pointer.read_by_cart;
}

Mouse mouse_read(void) {
    if (!devkit_on()) return (Mouse){0, 0, 0};
    pointer.read_by_cart = true;
    return (Mouse){pointer.x2 / 2, pointer.y2 / 2, pointer.buttons};
}

static ConsoleArea console_area;

void console_area_set(ConsoleArea area) {
    console_area = area;
}

Presentation presentation_now(void) {
    return (Presentation){drawstate.screen_mode, pointer_active(), pointer.x2 / 2, pointer.y2 / 2, console_area};
}

static void pointer_move(void) {
    if (!pointer_active()) return;
    int8_t dx = (int8_t)buttons[BTN_IDX_RIGHT] - (int8_t)buttons[BTN_IDX_LEFT];
    int8_t dy = (int8_t)buttons[BTN_IDX_DOWN] - (int8_t)buttons[BTN_IDX_UP];
    uint8_t step = fps == 60 ? 1 : 2;
    pointer.held = (dx || dy) ? MIN(pointer.held + step, 1000) : 0;
    // one pixel a 30fps frame at first, then one more for each 8 frames held, up to 4
    int16_t speed = MIN(1 + pointer.held / 16, 4) * step;
    pointer.x2 = MAX(0, MIN(pointer.x2 + dx * speed, 2 * (SCREEN_WIDTH - 1)));
    pointer.y2 = MAX(0, MIN(pointer.y2 + dy * speed, 2 * (SCREEN_HEIGHT - 1)));
    pointer.buttons = (buttons[BTN_IDX_A] ? 1 : 0) | (buttons[BTN_IDX_B] ? 2 : 0);
    for (uint8_t i = BTN_IDX_LEFT; i <= BTN_IDX_B; i++) {
        buttons[i] = 0;
        buttons_frame[i] = 0;
    }
}

#define BTNP_DELAY_REGISTER 0x5f5c
#define BTNP_INTERVAL_REGISTER 0x5f5d

// How long each button has been held, in 60ths of a second: pico-8 counts btnp's delays in 30fps frames
// whatever rate the cart runs at, and a 60fps frame is half of one.
static uint16_t buttons_held[BUTTON_COUNT];

// btnp is also true while a button is held: after a delay, then every interval, as poked at 0x5f5c and 0x5f5d
// (0 for the defaults of 15 and 4 frames, a delay of 255 for never)
static void buttons_repeat(void) {
    uint8_t delay = ram[BTNP_DELAY_REGISTER - 0x4300];
    uint8_t interval = ram[BTNP_INTERVAL_REGISTER - 0x4300];
    uint16_t first = (delay ? delay : 15) * 2;
    uint16_t every = (interval ? interval : 4) * 2;
    uint8_t step = fps == 60 ? 1 : 2;
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        if (!buttons[i]) {
            buttons_held[i] = 0;
            continue;
        }
        // the press itself is the backend's; this counts from it
        uint16_t since = buttons_held[i];
        if (delay != 255 && since >= first && (since - first) % every == 0) buttons_frame[i] = 1;
        // past the delay only the place within the interval matters, which keeps a long hold from overflowing
        since += step;
        buttons_held[i] = since >= first + every ? since - every : since;
    }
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
    pointer_move();
    buttons_repeat();
}

typedef struct {
    uint32_t deadline;
    FramePace pace;
} FrameSchedule;

// Each frame is due a period after the last one was, so a frame that runs long is made up by the ones after it, and
// a cart whose draws take a bit longer than a frame skips one now and then rather than every other. The lateness
// carried over is capped at two frames: skipping can't make up for draws that take twice as long, and a stall such
// as loading shouldn't be made up at all.
static FrameSchedule frame_schedule(uint32_t last_deadline, uint32_t n, uint8_t period) {
    if (period == 0) return (FrameSchedule){n, FRAME_ON_TIME};
    uint32_t deadline = last_deadline + period;
    int32_t late = (int32_t)(n - deadline);
    if (late < (int32_t)period) return (FrameSchedule){deadline, FRAME_ON_TIME};
    if (late > 2 * (int32_t)period) deadline = n - 2 * period;
    return (FrameSchedule){deadline, FRAME_BEHIND};
}

// ends the frame without looking at the pause button, which the pause menu's own frames need
static void frame_present(void) {
    rt_frame_end();
    gfx_flip();
    input_poll();
    uint32_t n = now();
    FrameSchedule schedule = frame_schedule(frame_deadline, n, ms_delay);
    frame_deadline = schedule.deadline;
    frame_pace = schedule.pace;
    if ((int32_t)(frame_deadline - n) > 0) {
		//printf("delaying for %u\n", frame_end_time - n);
        delay(frame_deadline - n);
    }

    frame_start_time = now();
}

void flip() {
    frame_present();
    pause_menu_poll();
    // every running cart comes through here each frame, also one looping on flip() in its top-level code
    const GameCart* asked = handoff_take_request();
    if (asked != NULL) handoff_load(asked, NULL, 0, NULL, 0);
}
#endif

