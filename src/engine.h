#include "fix32.h"
#ifndef ENGINE_H
#define ENGINE_H

#define BTN_IDX_LEFT 	0
#define BTN_IDX_RIGHT 	1
#define BTN_IDX_UP 		2
#define BTN_IDX_DOWN 	3
#define BTN_IDX_A 		4
#define BTN_IDX_B 		5
// pico-8's btn(6): opens the pause menu
#define BTN_IDX_PAUSE 	6

void gfx_rrect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, palidx_t color, bool fill);
void render_stretched(Spritesheet* s, int16_t sx, int16_t sy, int16_t sw, int16_t sh, int16_t dx, int16_t dy, int16_t dw, int16_t dh, bool flip_x, bool flip_y);
void render_many(Spritesheet* s, int16_t n, int16_t x0, int16_t y0, int paletteIdx, bool flip_x, bool flip_y, fix32_t width, fix32_t height);
inline void _fast_render(Spritesheet* s, uint16_t sx, uint16_t sy, int16_t x0, int16_t y0);
void reset_transparency();
void palettes_reset(void);
// the secondary palette as pico-8 boots with it, which pal() and pal(2) also bring back
void secondary_palette_reset(void);
void clip_set(uint8_t x0, uint8_t y0, uint8_t x1, uint8_t y1);

// the mouse as stat(32..34) and stat(38..39) report it: position, buttons (1 left, 2 right), and with pointer lock
// how far it moved in the last frame
typedef struct {
    uint8_t x, y, buttons;
    int16_t moved_x, moved_y;
} Mouse;
Mouse mouse_read(void);
typedef enum { MOUSE_NONE, MOUSE_DPAD_POINTER } MouseOffered;
void mouse_offer_set(MouseOffered offered);

// who the buttons are for: the cart, or the console's own screens, like the pause menu, which use them as they are
typedef enum { INPUT_CART, INPUT_CONSOLE } InputOwner;
void input_owner_set(InputOwner owner);

// The part of the screen the console drew over the cart's frame, like the pause menu's box, which shows in pico-8's
// own colors while the frame around it keeps the cart's screen palette. Empty when x0 >= x1.
typedef struct {
    uint8_t x0, y0, x1, y1;
} ConsoleArea;
void console_area_set(ConsoleArea area);

// pico-8's scanline palettes (0x5f5f): off, the rows flagged at 0x5f70 shown through the secondary palette (0x5f60)
// instead of the screen palette, or one color shown on each row as the secondary palette's entry for its band of 8
// rows, the next entry where the row is flagged
typedef enum { SCANLINES_OFF, SCANLINES_SECONDARY, SCANLINES_GRADIENT } ScanlineMode;

typedef struct {
    ScanlineMode mode;
    // the color a gradient recolors
    uint8_t color;
    // a bit per row, row 0 the lowest of the first byte
    uint8_t rows[SCREEN_HEIGHT / 8];
    // what each secondary palette entry shows
    color_t secondary[16];
} Scanlines;

// what turns the screen into what's shown: pico-8's screen mode, the mouse pointer when the d-pad drives one, what
// the console drew over the frame, and the scanline palettes
typedef struct {
    uint8_t screen_mode;
    bool pointer;
    uint8_t pointer_x, pointer_y;
    ConsoleArea console;
    Scanlines scanlines;
} Presentation;
// the colors row y shows, which are screen_colors unless the scanline palettes change them for the row; scratch is
// where the ones made for the row go
const color_t* row_colors(const Scanlines* scanlines, const color_t screen_colors[16], uint8_t y, color_t scratch[16]);
Presentation presentation_now(void);
void draw_state_reset(void);
void cartParser(const GameCart* parsingCart);
// the cart whose data cartParser loaded last, for reload()
static const GameCart* loaded_cart;
void flip();
// pico-8's time() counts frames rather than reading a clock: until the main loop runs, each flip() the cart calls is
// a frame, and then each pass of the loop is, while a flip() from _update or _draw isn't
typedef enum { CART_CLOCK_FLIPS, CART_CLOCK_MAIN_LOOP } CartClockDriver;
void cart_clock_start(void);
void cart_clock_main_loop_frame(uint8_t fps);

// how a running cart ends: CART_RUNNING is the main loop's first pass, run() restarts the cart, leaving
// through the pause menu exits to the cart menu, and load() starts the cart the handoff names
typedef enum { CART_RUNNING, CART_RESTART, CART_EXIT, CART_LOAD } CartEnd;
_Noreturn void cart_end(CartEnd how);
// what memory a cart starts with: load() hands the next cart all of it but the draw state and its registers
// (0x5f00-0x5f7f), as pico-8 does, which is how a game split over several carts passes its data, custom font and
// screen on
typedef enum { MEMORY_CLEARED, MEMORY_KEPT } StartingMemory;
// the machine as pico-8 starts a cart: drawing state, palettes, memory and sound
void engine_reset_cart(StartingMemory memory);
// drawing state, palettes and transparency as at boot, for the console's own screens
void engine_boot_look(void);
void engine_console_look(void);
void engine_presented_look(void);
// hides the buttons held now from everything that reads input, until each is released
void input_ignore_held(void);
// _update_buttons(): another update of btn() and btnp() within the frame, each a step of btnp's repeats
void input_update_buttons(void);
//static inline void put_pixel(uint8_t x, uint8_t y, const color_t p);
//uint16_t get_pixel(uint8_t x, uint8_t y);
// backend.h ?
volatile static bool suspended;
#endif
