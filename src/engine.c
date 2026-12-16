#ifndef ENGINE
#define ENGINE
#include "data.h"
#include "engine.h"
#include "backend.h"

static bool     wants_to_quit = false;
// the frame rate frames are paced at, as _set_fps sets it, and the period that gives, 0 for unpaced
static int16_t  fps = 30;
static uint16_t ms_delay = 33;
static uint32_t frame_start_time;
static uint32_t frame_deadline;
typedef enum { FRAME_ON_TIME, FRAME_BEHIND } FramePace;
// whether the frame that just ended left the cart a whole frame behind, which the next draw is skipped to make up
static FramePace frame_pace = FRAME_ON_TIME;

// what stat(7) reports: the frames shown in the last whole second, the target rate until a second has passed
static struct {
    uint32_t since;
    uint16_t frames;
    int16_t rate;
} shown_rate;

// a rate past 1000 is as fast as frames come, and one of 0 or less too, as pico-8's stat(8) still reports it
static void frame_rate_set(int16_t rate) {
    fps = rate;
    ms_delay = rate > 0 && rate <= 1000 ? 1000 / rate : 0;
    shown_rate.since = now();
    shown_rate.frames = 0;
    shown_rate.rate = rate;
}

static void shown_rate_count(void) {
    shown_rate.frames++;
    uint32_t elapsed = now() - shown_rate.since;
    if (elapsed < 1000) return;
    // the second is closed at a frame's end, so it runs a little over and would count a frame too many; scaled to
    // exactly a second it doesn't
    shown_rate.rate = (shown_rate.frames * 1000 + elapsed / 2) / elapsed;
    shown_rate.frames = 0;
    shown_rate.since = now();
}

// what extcmd asks of the console, done at the end of a frame
typedef enum {
    CART_REQUEST_NONE,
    // reset: pico-8 starts the cart over after the frame that follows the request's
    CART_REQUEST_RESET_AFTER_NEXT,
    CART_REQUEST_RESET,
    CART_REQUEST_PAUSE,
    CART_REQUEST_SHUTDOWN,
} CartRequest;

static CartRequest cart_request;

//#include "synth.c"
#include "hud.c"
#include "sfx.c"
#include "cartdata.c"
#include "memory.c"
#include "pico8api.c"
#include "settings.c"
#include "handoff.c"
#include "console_menu.c"

static bool system_menu_held;
// whether the system menu button went down at the last read
static bool system_menu_pressed;

#include "pause_menu.c"
#include "cart_api.c"
#include <string.h>
#include <stdbool.h>


void reset_transparency() {
    memset(drawstate.transparency, 0, sizeof(drawstate.transparency));
    drawstate.transparency[0] = PALT_BIT;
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

// The screen palette the frame on the display was presented with. Starting a cart resets the palette in memory but
// leaves the last frame on the screen, so a cart that loads another before presenting anything, like a bootstrap
// cart between a title and its level, still shows the title's frame in the title's colors, as pico-8 does.
static uint8_t presented_screen_palette[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

// for the console drawing over the frame on the display, as it was presented, whatever the cart running now has done
// to the screen palette since
void engine_presented_look(void) {
    engine_boot_look();
    for (uint8_t i = 0; i < 16; i++) screen_color_set(i, presented_screen_palette[i]);
}

// the registers at 0x5f20-0x5f7f this engine keeps in memory, as pico-8 boots with them: zero but for where the
// sprite sheet, screen and map are placed, the map's width and the bitplane mask
static void memory_registers_boot(void) {
    memset(&ram[0x5f20 - 0x4300], 0, 0x60);
    secondary_palette_reset();
    *ram_byte(0x5f54) = 0x00;
    *ram_byte(SCREEN_ADDR_REGISTER) = 0x60;
    // after 0x5f54, which it reads
    set_draw_target(0x60);
    *ram_byte(0x5f56) = 0x20;
    *ram_byte(0x5f57) = 0x80;
    map_layout_update();
    *ram_byte(0x5f5e) = 0xff;
}

// reset(): pico-8 sets its draw state back to how it boots, all but the print cursor and 0x5f24
void draw_state_reset(void) {
    uint8_t cursor_x = drawstate.cursor_x, cursor_y = drawstate.cursor_y;
    int16_t tline_precision = drawstate.tline_precision;
    uint8_t kept = ram[0x5f24 - 0x4300];
    drawstate = drawstate_at_boot;
    drawstate.cursor_x = cursor_x;
    drawstate.cursor_y = cursor_y;
    drawstate.tline_precision = tline_precision;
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
// With pointer lock (bit 0x4) pico-8 hides the pointer and stat(38) and stat(39) give how far the mouse moved in the
// last frame, which here is how far the d-pad moved the pointer, edges or not.
typedef struct {
    int16_t x2, y2;
    // the last frame's move, in half pixels
    int16_t moved_x2, moved_y2;
    uint8_t buttons;
    uint16_t held;
    bool read_by_cart;
} Pointer;

#define DEVKIT_POINTER_LOCK 0x4
// pico-8 gives a locked mouse's moves in the desktop's pixels, of which its window at the size it opens with shows 4
// to each of the screen's
#define DESKTOP_PIXELS_PER_PIXEL 4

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
    pcm_clear();
    cart_request = CART_REQUEST_NONE;
}

void engine_init() {
    drawstate_at_boot = drawstate;
    // the sheet's staging goes past the end of upper memory, as one allocation the console's heap puts in PSRAM
    upper_ram = calloc(0x10000 - UPPER_RAM_START + 0x2000, 1);
    assert(upper_ram != NULL);
    sheet_staging = upper_ram + (0x10000 - UPPER_RAM_START);
    loaded_rom = malloc(ROM_SIZE);
    assert(loaded_rom != NULL);
    reset_transparency();
    // the menu's frames are paced before any cart's loop sets the deadline, and the clock can be anywhere in its
    // range, so a deadline left at 0 can read as far in the future
    frame_deadline = now();

    memset(map_data, 0, sizeof(map_data));


    printf("Parsing font \n");
    font_rows_init();
    sound_init();

    printf("Parsing HUD \n");
//    init_pink_noise_gen(&osc);
}

void cartParser(const GameCart* parsingCart) {
	loaded_cart = parsingCart;
	_Static_assert(sizeof(graphics.game.sprite_data) == 2 * 0x2000, "the sheet holds the cart's 8KB of sprites unpacked");
	rom_load(parsingCart);
}
// Buttons that went to the console's own screens, as bits of buttons[]: the cart doesn't see them until they
// have been let go, so the press that picks a menu entry doesn't also act in what comes next.
static uint8_t buttons_awaiting_release;

// The buttons as the last poll left them for the cart, once the console's own screens and the d-pad pointer have
// taken theirs: what an update within the frame goes back to, over anything the cart poked at 0x5f4c since.
static uint8_t buttons_polled[BUTTON_COUNT];

// What the hardware held at its last read, and at the one before it. A press is a button down at the last read and
// not at the one before: pico-8 0.2.7 takes neither from what a cart poked at 0x5f4c in between, so a held button
// the cart poked off isn't pressed again at the next frame, and one it kept poked on still is when it goes down.
static bool hardware_buttons[BUTTON_COUNT];
static bool hardware_buttons_before[BUTTON_COUNT];

void input_ignore_held(void) {
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        if (hardware_buttons[i]) buttons_awaiting_release |= 1 << i;
    }
    memset(buttons, 0, sizeof(buttons));
    memset(buttons_polled, 0, sizeof(buttons_polled));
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

// Carts that offer a mouse take the first click they see as the player choosing it, and with the d-pad pointer
// every button press is a click, so a player can never pick the controller; until the pointer is something the
// player turns on, the console offers no mouse at all.
static MouseOffered mouse_offered = MOUSE_NONE;

void mouse_offer_set(MouseOffered offered) {
    mouse_offered = offered;
}

static bool pointer_locked(void) {
    return ram[DEVKIT_REGISTER - 0x4300] & DEVKIT_POINTER_LOCK;
}

Mouse mouse_read(void) {
    if (!devkit_on() || mouse_offered == MOUSE_NONE) return (Mouse){0};
    pointer.read_by_cart = true;
    Mouse mouse = {.x = pointer.x2 / 2, .y = pointer.y2 / 2, .buttons = pointer.buttons};
    if (!pointer_locked()) return mouse;
    mouse.moved_x = pointer.moved_x2 * DESKTOP_PIXELS_PER_PIXEL / 2;
    mouse.moved_y = pointer.moved_y2 * DESKTOP_PIXELS_PER_PIXEL / 2;
    return mouse;
}

static ConsoleArea console_area;

void console_area_set(ConsoleArea area) {
    console_area = area;
}

#define SCANLINE_MODE_REGISTER 0x5f5f
#define SCANLINE_ROWS 0x5f70
// pico-8 0.2.7 takes 0x5f5f as exactly 0x10, or 0x30 with the gradient's color in the low nibble; anything else is off
#define SCANLINES_SECONDARY_VALUE 0x10
#define SCANLINES_GRADIENT_VALUE 0x30

static Scanlines scanlines_now(void) {
    uint8_t reg = ram[SCANLINE_MODE_REGISTER - 0x4300];
    ScanlineMode mode = reg == SCANLINES_SECONDARY_VALUE             ? SCANLINES_SECONDARY
                        : (reg & 0xf0) == SCANLINES_GRADIENT_VALUE ? SCANLINES_GRADIENT
                                                                   : SCANLINES_OFF;
    Scanlines scanlines = {.mode = mode};
    if (mode == SCANLINES_OFF) return scanlines;
    scanlines.color = reg & 0xf;
    memcpy(scanlines.rows, &ram[SCANLINE_ROWS - 0x4300], sizeof(scanlines.rows));
    for (uint8_t i = 0; i < 16; i++) scanlines.secondary[i] = screen_entry_color(ram[SECONDARY_PALETTE - 0x4300 + i]);
    return scanlines;
}

Presentation presentation_now(void) {
    return (Presentation){drawstate.screen_mode, pointer_active() && !pointer_locked(), pointer.x2 / 2, pointer.y2 / 2,
                          console_area, scanlines_now()};
}

static void pointer_move(void) {
    if (!pointer_active()) return;
    int8_t dx = (int8_t)buttons[BTN_IDX_RIGHT] - (int8_t)buttons[BTN_IDX_LEFT];
    int8_t dy = (int8_t)buttons[BTN_IDX_DOWN] - (int8_t)buttons[BTN_IDX_UP];
    uint8_t step = fps == 60 ? 1 : 2;
    pointer.held = (dx || dy) ? MIN(pointer.held + step, 1000) : 0;
    // one pixel a 30fps frame at first, then one more for each 8 frames held, up to 4
    int16_t speed = MIN(1 + pointer.held / 16, 4) * step;
    pointer.moved_x2 = dx * speed;
    pointer.moved_y2 = dy * speed;
    pointer.x2 = MAX(0, MIN(pointer.x2 + dx * speed, 2 * (SCREEN_WIDTH - 1)));
    pointer.y2 = MAX(0, MIN(pointer.y2 + dy * speed, 2 * (SCREEN_HEIGHT - 1)));
    pointer.buttons = (buttons[BTN_IDX_A] ? 1 : 0) | (buttons[BTN_IDX_B] ? 2 : 0);
    for (uint8_t i = BTN_IDX_LEFT; i <= BTN_IDX_B; i++) buttons[i] = 0;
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
        // the press itself is buttons_update's; this counts from it
        uint16_t since = buttons_held[i];
        if (delay != 255 && since >= first && (since - first) % every == 0) buttons_frame[i] = 1;
        // past the delay only the place within the interval matters, which keeps a long hold from overflowing
        since += step;
        buttons_held[i] = since >= first + every ? since - every : since;
    }
}

// one update of what btn() and btnp() see, as pico-8 makes at each frame and at each _update_buttons()
static void buttons_update(void) {
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        buttons[i] = buttons_polled[i];
        buttons_frame[i] = buttons_polled[i] && !hardware_buttons_before[i];
    }
    // the other players' buttons a cart poked last frame are let go
    memset(&ram[BUTTON_STATES + 1 - 0x4300], 0, PLAYER_COUNT - 1);
    buttons_repeat();
}

void input_update_buttons(void) {
    // the hardware is read once a frame, so this update has the last read's buttons, none of them newly pressed
    memcpy(hardware_buttons_before, hardware_buttons, sizeof(hardware_buttons_before));
    buttons_update();
}

static void input_poll(void) {
    cartdata_frame();
    InputRead read = handle_input();
    wants_to_quit = read.quit;
    memcpy(hardware_buttons_before, hardware_buttons, sizeof(hardware_buttons_before));
    memcpy(hardware_buttons, read.held, sizeof(hardware_buttons));
    system_menu_pressed = read.system_menu && !system_menu_held;
    system_menu_held = read.system_menu;
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        buttons[i] = read.held[i];
        if (!(buttons_awaiting_release >> i & 1)) continue;
        if (!buttons[i]) {
            buttons_awaiting_release &= ~(1 << i);
            continue;
        }
        buttons[i] = 0;
    }
    // pico-8 has btn(6) only on the frame pause goes down, however long it's held: carts that toggle something on
    // btn(6) would toggle it every frame of a press
    buttons[BTN_IDX_PAUSE] = buttons[BTN_IDX_PAUSE] && !hardware_buttons_before[BTN_IDX_PAUSE];
    pointer_move();
    memcpy(buttons_polled, buttons, sizeof(buttons_polled));
    buttons_update();
}

typedef struct {
    uint32_t deadline;
    FramePace pace;
} FrameSchedule;

// Each frame is due a period after the last one was, so a frame that runs long is made up by the ones after it, and
// a cart whose draws take a bit longer than a frame skips one now and then rather than every other. The lateness
// carried over is capped at two frames: skipping can't make up for draws that take twice as long, and a stall such
// as loading shouldn't be made up at all.
static FrameSchedule frame_schedule(uint32_t last_deadline, uint32_t n, uint16_t period) {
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
    memcpy(presented_screen_palette, screen_palette, sizeof(presented_screen_palette));
    shown_rate_count();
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

static void cart_request_serve(void) {
    CartRequest request = cart_request;
    cart_request = request == CART_REQUEST_RESET_AFTER_NEXT ? CART_REQUEST_RESET : CART_REQUEST_NONE;
    if (request == CART_REQUEST_RESET) cart_end(CART_RESTART);
    // the console's menu is where an exported binary's shutdown goes back to
    if (request == CART_REQUEST_SHUTDOWN) cart_end(CART_EXIT);
    if (request == CART_REQUEST_PAUSE) pause_menu_run();
}

void flip() {
    frame_present();
    cart_request_serve();
    pause_menu_poll();
    // every running cart comes through here each frame, also one looping on flip() in its top-level code
    const GameCart* asked = handoff_take_request();
    if (asked != NULL) handoff_load(asked, NULL, 0, NULL, 0);
}
#endif

