#include "pico8api.h"
#include "engine.h"
#include "backend.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

void gfx_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, const palidx_t color);

// callers have to ensure this is not called with x > SCREEN_WIDTH or y > SCREEN_HEIGHT
// The clip rectangle as pico-8 stores its corners, which can be past the screen and even crossed; drawing uses
// them kept on the screen, worked out here once instead of for every pixel
void clip_set(uint8_t x0, uint8_t y0, uint8_t x1, uint8_t y1) {
    drawstate.clip_corners[0] = x0;
    drawstate.clip_corners[1] = y0;
    drawstate.clip_corners[2] = x1;
    drawstate.clip_corners[3] = y1;
    drawstate.clip = (ClipBounds){MIN(x0, SCREEN_WIDTH), MIN(y0, SCREEN_HEIGHT), MIN(x1, SCREEN_WIDTH),
                                  MIN(y1, SCREEN_HEIGHT)};
}

static inline ClipBounds clip_bounds(void) {
    return drawstate.clip;
}

static inline bool clipped(int16_t x, int16_t y) {
    return x < drawstate.clip.x0 || x >= drawstate.clip.x1 || y < drawstate.clip.y0 || y >= drawstate.clip.y1;
}

CACHE_PROOF void put_pixel(uint8_t x, uint8_t y, palidx_t p){
    if (x&0x1) {
        draw_target[(y*SCREEN_WIDTH/2+x/2)] &= 0x0f;
        draw_target[(y*SCREEN_WIDTH/2+x/2)] |= (pal_map[p] << 4);
    } else {
        draw_target[(y*SCREEN_WIDTH/2+x/2)] &= 0xf0;
        draw_target[(y*SCREEN_WIDTH/2+x/2)] |= pal_map[p];
    }
}

// a horizontal run of one color: clipped once and written two pixels per byte, which is how every filled
// shape draws; plotting each pixel costs a bounds check, a palette lookup and a nibble read-modify-write
CACHE_PROOF void fill_span(int16_t x0, int16_t x1, int16_t y, palidx_t color) {
    ClipBounds clip = clip_bounds();
    if (y < clip.y0 || y >= clip.y1) return;
    x0 = MAX(x0, clip.x0);
    x1 = MIN(x1, clip.x1 - 1);
    if (x0 > x1) return;
    uint8_t c = pal_map[color];
    uint8_t* row = &draw_target[y * SCREEN_WIDTH / 2];
    // odd x is a byte's high nibble
    if (x0 & 1) {
        row[x0 / 2] = (row[x0 / 2] & 0x0f) | (c << 4);
        x0++;
    }
    if (x0 <= x1 && !(x1 & 1)) {
        row[x1 / 2] = (row[x1 / 2] & 0xf0) | c;
        x1--;
    }
    if (x0 < x1) memset(&row[x0 / 2], c | (c << 4), (x1 - x0 + 1) / 2);
}

// a color already through the draw palette, at a position known to be on screen
static inline void plot(int16_t x, int16_t y, uint8_t c) {
    uint8_t* b = &draw_target[y * SCREEN_WIDTH / 2 + x / 2];
    *b = (x & 1) ? (*b & 0x0f) | (c << 4) : (*b & 0xf0) | c;
}

static inline bool pattern_set_at(int16_t x, int16_t y) {
    return drawstate.fill_pattern >> (15 - ((y & 3) * 4 + (x & 3))) & 1;
}

// a color already through the draw palette, under the fill pattern and drawn through the secondary palette: its pair's
// low color where the pattern is clear, the high one where it's set, unless that's transparent
static inline void plot_secondary(int16_t x, int16_t y, uint8_t c) {
    uint8_t pair = ram[SECONDARY_PALETTE - 0x4300 + c];
    if (!pattern_set_at(x, y)) {
        plot(x, y, pair & 0xf);
        return;
    }
    if (!drawstate.fill_transparent) plot(x, y, pair >> 4);
}

// a sprite pixel, its color through the draw palette; fillp's sprite flag puts it under the pattern
static inline void sprite_plot(int16_t x, int16_t y, uint8_t c) {
    if (drawstate.fill_value & FILL_SPRITES) plot_secondary(x, y, c);
    else plot(x, y, c);
}

#define SPRITE_TRANSPARENT 0xFF
// what each sprite color draws as: its draw palette color, or nothing when transparent; worked out once per
// sprite instead of for every pixel. A paletteIdx other than -1 draws every opaque pixel in that color.
static void sprite_colors(uint8_t lut[16], int paletteIdx) {
    for (uint8_t i = 0; i < 16; i++) {
        lut[i] = drawstate.transparency[i] ? SPRITE_TRANSPARENT : pal_map[paletteIdx != -1 ? paletteIdx : i];
    }
}

// The table sprite_colors makes for the draw palette and transparency as they are. Carts draw many sprites and tline
// pieces between changes to either, so it's made again only after one; comparing the palette instead cost more than
// making the table.
static const uint8_t* draw_colors(void) {
    static uint32_t made_at = UINT32_MAX;
    static uint8_t lut[16];
    if (made_at == draw_colors_changes) return lut;
    sprite_colors(lut, -1);
    made_at = draw_colors_changes;
    return lut;
}

void guarded_put_pixel(int16_t x, int16_t y, palidx_t p){
	if (!clipped(x, y)) put_pixel(x, y, p);
}

// Inverted fills (0x5f34): while a filled shape is drawn its rows are only measured, then everything inside the
// clip but the shape is filled. Each of these shapes covers one run per row.
static bool inverting;
static int16_t inverted_left[SCREEN_HEIGHT], inverted_right[SCREEN_HEIGHT];

static void inverted_note(int16_t x0, int16_t x1, int16_t y) {
    if (y < 0 || y >= SCREEN_HEIGHT) return;
    inverted_left[y] = MIN(inverted_left[y], x0);
    inverted_right[y] = MAX(inverted_right[y], x1);
}

void inverted_begin(void) {
    inverting = true;
    for (int16_t y = 0; y < SCREEN_HEIGHT; y++) {
        inverted_left[y] = INT16_MAX;
        inverted_right[y] = INT16_MIN;
    }
}

void shape_span(int16_t x0, int16_t x1, int16_t y, palidx_t color);

void inverted_end(palidx_t color) {
    inverting = false;
    ClipBounds clip = clip_bounds();
    for (int16_t y = clip.y0; y < clip.y1; y++) {
        if (inverted_left[y] > inverted_right[y]) {
            shape_span(clip.x0, clip.x1 - 1, y, color);
            continue;
        }
        shape_span(clip.x0, inverted_left[y] - 1, y, color);
        shape_span(inverted_right[y] + 1, clip.x1 - 1, y, color);
    }
}

// a shape's pixel under the fill pattern, which is aligned to the screen; sprites and text don't go through
// here, since fillp doesn't apply to them
CACHE_PROOF void shape_pixel(int16_t x, int16_t y, palidx_t color) {
    if (inverting) {
        inverted_note(x, x, y);
        return;
    }
    if (clipped(x, y)) return;
    // the secondary palette's pair, for a color through the draw palette, stands in for the pen's two colors
    if (drawstate.fill_value & FILL_SECONDARY_GLOBALLY) {
        plot_secondary(x, y, pal_map[color]);
        return;
    }
    if (pattern_set_at(x, y)) {
        if (drawstate.fill_transparent) return;
        color = drawstate.fill_secondary;
    }
    put_pixel(x, y, color);
}

// a run of a shape's pixels under the fill pattern, clipped once and written a byte at a time; kept out of
// shape_span so the plain fills that call it stay small enough to inline
static __attribute__((noinline)) CACHE_PROOF void pattern_span(int16_t x0, int16_t x1, int16_t y, palidx_t color) {
    ClipBounds clip = clip_bounds();
    if (y < clip.y0 || y >= clip.y1) return;
    x0 = MAX(x0, clip.x0);
    x1 = MIN(x1, clip.x1 - 1);
    if (x0 > x1) return;
    // what shape_pixel draws where the pattern is clear and where it's set, which repeats every 4 pixels along a row
    uint8_t clear = pal_map[color], set = pal_map[drawstate.fill_secondary];
    if (drawstate.fill_value & FILL_SECONDARY_GLOBALLY) {
        uint8_t pair = ram[SECONDARY_PALETTE - 0x4300 + clear];
        clear = pair & 0xf;
        set = pair >> 4;
    }
    uint8_t bits = drawstate.fill_pattern >> (12 - (y & 3) * 4) & 0xf;
    uint8_t colors[4];
    for (uint8_t k = 0; k < 4; k++) {
        colors[k] = !(bits >> (3 - k) & 1) ? clear : drawstate.fill_transparent ? SPRITE_TRANSPARENT : set;
    }
    // the two bytes a row's pattern makes, at x % 4 of 0 and 2, with the nibbles a transparent set bit keeps
    uint8_t value[2], keep[2];
    for (uint8_t j = 0; j < 2; j++) {
        uint8_t left = colors[2 * j], right = colors[2 * j + 1];
        keep[j] = (left == SPRITE_TRANSPARENT ? 0x0f : 0) | (right == SPRITE_TRANSPARENT ? 0xf0 : 0);
        value[j] = ((left & 0x0f) | right << 4) & ~keep[j];
    }
    uint8_t* row = &draw_target[y * SCREEN_WIDTH / 2];
    int16_t x = x0;
    if (x & 1) {
        if (colors[x & 3] != SPRITE_TRANSPARENT) plot(x, y, colors[x & 3]);
        x++;
    }
    for (; x + 1 <= x1; x += 2) {
        uint8_t j = (x >> 1) & 1;
        row[x / 2] = (row[x / 2] & keep[j]) | value[j];
    }
    if (x <= x1 && colors[x & 3] != SPRITE_TRANSPARENT) plot(x, y, colors[x & 3]);
}

CACHE_PROOF void shape_span(int16_t x0, int16_t x1, int16_t y, palidx_t color) {
    if (inverting) {
        inverted_note(x0, x1, y);
        return;
    }
    if (drawstate.fill_pattern == 0 && !(drawstate.fill_value & FILL_SECONDARY_GLOBALLY)) {
        fill_span(x0, x1, y, color);
        return;
    }
    pattern_span(x0, x1, y, color);
}

// pico-8's ovals, read back from pico-8 drawing every box up to 40x40 and thousands of others: a box w wide and h tall
// holds an ellipse with half-axes a = w/2 and b = h/2, rounded down, about its middle, whose middle column, or middle
// row, is doubled when w, or h, is odd. The row y rows from the middle reaches x columns out from it, x the most that
// either region's midpoint rule allows: (x/a)^2 + ((y-1/2)/b)^2 <= 1, as the flat region steps along a row, or
// ((x-1/2)/a)^2 + (y/b)^2 <= 1, as the steep region rounds to the nearest column. Rows are found one from the next
// with each rule's slack kept in integers, so a row costs the columns it gives up rather than a square root.
typedef struct {
    int32_t x, y;
    // 4a^2b^2 less each rule's left side, scaled by 4a^2b^2; the rule holds while its slack isn't negative
    int64_t flat, steep;
    // what each slack gains as x steps in and loses as y steps out, which change by 8b^2 and 8a^2 a step; the
    // board's core has no 64-bit multiply, so a step adds instead
    int64_t flat_in, steep_in, flat_out, steep_out, step_b, step_a;
} OvalRows;

static uint32_t isqrt64(uint64_t n) {
    uint64_t root = 0, bit = 1ull << 62;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= root + bit) {
            n -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)root;
}

// the rows from row y on, y no further out than b; past the middle row the reach of the first is worked out with
// square roots, the oval's only division
static OvalRows oval_rows(int32_t a, int32_t b, int32_t y) {
    int64_t a2 = (int64_t)a * a, b2 = (int64_t)b * b;
    int64_t x = a;
    if (y > 0) {
        uint64_t odd = (uint64_t)(2 * y - 1) * (uint64_t)(2 * y - 1);
        uint32_t flat = isqrt64((uint64_t)a2 * (4 * (uint64_t)b2 - odd) / (4 * (uint64_t)b2));
        uint32_t steep = (isqrt64(4 * (uint64_t)a2 * ((uint64_t)b2 - (uint64_t)y * y) / (uint64_t)b2) + 1) / 2;
        x = MAX(flat, steep);
    }
    int64_t whole = 4 * a2 * b2;
    return (OvalRows){
        .x = (int32_t)x,
        .y = y,
        .flat = whole - 4 * x * x * b2 - a2 * (2 * y - 1) * (2 * y - 1),
        .steep = whole - (2 * x - 1) * (2 * x - 1) * b2 - 4 * a2 * y * y,
        .flat_in = 4 * b2 * (2 * x - 1),
        .steep_in = 8 * b2 * (x - 1),
        .flat_out = 8 * a2 * y,
        .steep_out = 4 * a2 * (2 * y + 1),
        .step_b = 8 * b2,
        .step_a = 8 * a2,
    };
}

static void oval_next_row(OvalRows* r) {
    r->flat -= r->flat_out;
    r->steep -= r->steep_out;
    r->flat_out += r->step_a;
    r->steep_out += r->step_a;
    r->y++;
    while (r->x > 0 && r->flat < 0 && r->steep < 0) {
        r->flat += r->flat_in;
        r->steep += r->steep_in;
        r->flat_in -= r->step_b;
        r->steep_in -= r->step_b;
        r->x--;
    }
}

typedef enum { OVAL_FILLED, OVAL_OUTLINED } OvalStyle;

static void oval_draw(int16_t x0, int16_t y0, int16_t x1, int16_t y1, palidx_t color, OvalStyle style) {
    if (x0 > x1) { int16_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int16_t t = y0; y0 = y1; y1 = t; }
    int32_t w = (int32_t)x1 - x0, h = (int32_t)y1 - y0;
    int32_t a = w / 2, b = h / 2;
    // the middle column, and the one after it when the width is odd
    int32_t left = x0 + a, right = left + (w & 1);
    int32_t top = y0 + b, bottom = top + (h & 1);
    // only the rows inside the clip are walked; above the middle row y is top - y, below it bottom + y
    ClipBounds clip = clip_bounds();
    int32_t first = MAX(0, MIN(top - (clip.y1 - 1), clip.y0 - bottom));
    int32_t last = MIN(b, MAX(top - clip.y0, clip.y1 - 1 - bottom));
    if (first > last) return;
    OvalRows rows = oval_rows(a, b, first);
    for (int32_t y = first; y <= last; y++) {
        int32_t x = rows.x;
        // an outline is the pixels of the filled oval with a side open: the ends of each row, and what the row
        // further out, which is never wider, leaves uncovered
        int32_t inner = -1;
        if (y < b) {
            oval_next_row(&rows);
            inner = MIN(x - 1, rows.x);
        }
        int32_t rows_y[2] = {top - y, bottom + y};
        for (uint8_t i = 0; i < (rows_y[0] == rows_y[1] ? 1 : 2); i++) {
            if (style == OVAL_FILLED || left - inner - 1 >= right + inner) {
                shape_span(left - x, right + x, rows_y[i], color);
                continue;
            }
            shape_span(left - x, left - inner - 1, rows_y[i], color);
            shape_span(right + inner + 1, right + x, rows_y[i], color);
        }
    }
}

void gfx_ovalfill(int16_t x0, int16_t y0, int16_t x1, int16_t y1, palidx_t p) {
    oval_draw(x0, y0, x1, y1, p, OVAL_FILLED);
}

void gfx_oval(int16_t x0, int16_t y0, int16_t x1, int16_t y1, palidx_t p) {
    oval_draw(x0, y0, x1, y1, p, OVAL_OUTLINED);
}

// Circles step around an octant with the midpoint algorithm, its error starting at 1 - r, which is what gives
// pico-8's shapes; circfill spans between the points that circ plots. widen (0 or 1) moves the right and bottom
// halves that far out, doubling the middle column and row, for 0x5f36's even circles.
void gfx_circlefill(int16_t cx, int16_t cy, int16_t radius, int16_t widen, palidx_t p) {
    if (radius < 0) return;
    int16_t x = radius, y = 0, err = 1 - radius;
    while (x >= y) {
        shape_span(cx - x, cx + x + widen, cy + y + widen, p);
        shape_span(cx - x, cx + x + widen, cy - y, p);
        shape_span(cx - y, cx + y + widen, cy + x + widen, p);
        shape_span(cx - y, cx + y + widen, cy - x, p);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

void gfx_circle(int32_t cx, int32_t cy, int32_t radius, int32_t widen, palidx_t color) {
    if (radius < 0) return;
    int32_t x = radius, y = 0, err = 1 - radius;
    while (x >= y) {
        shape_pixel(cx + x + widen, cy + y + widen, color);
        shape_pixel(cx - x, cy + y + widen, color);
        shape_pixel(cx + x + widen, cy - y, color);
        shape_pixel(cx - x, cy - y, color);
        shape_pixel(cx + y + widen, cy + x + widen, color);
        shape_pixel(cx - y, cy + x + widen, color);
        shape_pixel(cx + y + widen, cy - x, color);
        shape_pixel(cx - y, cy - x, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

void gfx_cls(palidx_t c) {
    memset(draw_target, ((c & 0xf) << 4) | (c & 0xf), sizeof(frontbuffer));
}

void gfx_rect(int16_t x0, int16_t y0, int16_t x2, int16_t y2, const palidx_t color) {
    // pico-8 takes the corners in either order, as rectfill does
    if (x0 > x2) { int16_t t = x0; x0 = x2; x2 = t; }
    if (y0 > y2) { int16_t t = y0; y0 = y2; y2 = t; }
    shape_span(x0, x2, y0, color);
    shape_span(x0, x2, y2, color);
    // the edges stay where they are when they're clipped; only what's inside the clip is drawn
    ClipBounds clip = clip_bounds();
    for (int16_t y = MAX(y0 + 1, clip.y0); y <= MIN(y2 - 1, clip.y1 - 1); y++) {
        shape_pixel(x0, y, color);
        shape_pixel(x2, y, color);
    }
}

// How far row `row` of an h-tall box with corner radius r is inset from each side. Pico-8's corners are those of a
// circle one wider than the radius, stepped as circles are (gfx_circle), over the radius's rows.
static int16_t rrect_inset(int16_t row, int16_t h, int16_t r) {
    int16_t from_edge = row < h / 2 ? row : h - 1 - row;
    if (from_edge >= r) return 0;
    int16_t circle = r + 1, wanted = circle - from_edge, half = 0;
    int16_t x = circle, y = 0, err = 1 - circle;
    while (x >= y) {
        if (y == wanted) half = MAX(half, x);
        if (x == wanted) half = MAX(half, y);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
    return circle - half;
}

// pico-8's rounded rectangles take a size rather than a second corner; the radius is capped a pixel short of half
// the size
void gfx_rrect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, palidx_t color, bool fill) {
    if (w <= 0 || h <= 0) return;
    r = MAX(0, MIN(r, MIN(w, h) / 2 - 1));
    for (int16_t row = 0; row < h; row++) {
        int16_t inset = rrect_inset(row, h, r);
        if (fill || row == 0 || row == h - 1) {
            shape_span(x + inset, x + w - 1 - inset, y + row, color);
            continue;
        }
        // the corner arcs: from this row's edge to just short of where the row nearer the edge starts
        int16_t outer = rrect_inset(row < h / 2 ? row - 1 : row + 1, h, r);
        int16_t run = MAX(inset, outer - 1);
        shape_span(x + inset, x + run, y + row, color);
        shape_span(x + w - 1 - run, x + w - 1 - inset, y + row, color);
    }
}

CACHE_PROOF void gfx_rectfill(int16_t x0, int16_t y0, int16_t x2, int16_t y2, const palidx_t color) {
    // this is _inclusive_, and pico-8 takes the corners in either order
    if (x0 > x2) { int16_t t = x0; x0 = x2; x2 = t; }
    if (y0 > y2) { int16_t t = y0; y0 = y2; y2 = t; }
    ClipBounds clip = clip_bounds();
    for (int16_t y = MAX(y0, clip.y0); y <= MIN(y2, clip.y1 - 1); y++) shape_span(x0, x2, y, color);
}

// The screen pixel a shown pixel comes from under pico-8's screen transformation (0x5f2c): bit 7 flips or
// rotates the whole screen, otherwise bit 2 mirrors the left or top half (bits 0 and 1) into the other, and
// without it bits 0 and 1 stretch the left or top half over the screen.
// the d-pad mouse's pointer: an arrow, outlined so it shows on any color
static const uint8_t POINTER_OUTLINE[] = {0x01, 0x03, 0x05, 0x09, 0x11, 0x1d, 0x03};
static const uint8_t POINTER_FILL[] = {0x00, 0x00, 0x02, 0x06, 0x0e, 0x02, 0x00};

static palidx_t screen_pixel(const palidx_t* screen, uint8_t mode, uint8_t x, uint8_t y);

// whether the pointer covers the pixel
static bool pointer_at(Presentation shown, uint8_t x, uint8_t y) {
    int16_t px = x - shown.pointer_x, py = y - shown.pointer_y;
    if (px < 0 || px >= 8 || py < 0 || py >= (int16_t)sizeof(POINTER_OUTLINE)) return false;
    return ((POINTER_FILL[py] | POINTER_OUTLINE[py]) >> px & 1) != 0;
}

palidx_t shown_pixel(const palidx_t* screen, const Presentation* shown, uint8_t x, uint8_t y) {
    if (shown->pointer && pointer_at(*shown, x, y)) {
        int16_t px = x - shown->pointer_x, py = y - shown->pointer_y;
        return POINTER_FILL[py] >> px & 1 ? 7 : 0;
    }
    return screen_pixel(screen, shown->screen_mode, x, y);
}

const color_t* row_colors(const Scanlines* scanlines, const color_t screen_colors[16], uint8_t y, color_t scratch[16]) {
    if (scanlines->mode == SCANLINES_OFF) return screen_colors;
    bool flagged = scanlines->rows[y / 8] >> (y % 8) & 1;
    if (scanlines->mode == SCANLINES_SECONDARY) return flagged ? scanlines->secondary : screen_colors;
    memcpy(scratch, screen_colors, 16 * sizeof(color_t));
    scratch[scanlines->color] = scanlines->secondary[(y / 8 + flagged) % 16];
    return scratch;
}

color_t shown_color(const palidx_t* screen, const Presentation* shown, const color_t screen_colors[16], uint8_t x,
                    uint8_t y) {
    palidx_t p = shown_pixel(screen, shown, x, y);
    // the pointer and what the console drew are the console's, which a cart's screen palette doesn't recolor
    const ConsoleArea a = shown->console;
    bool console = x >= a.x0 && x < a.x1 && y >= a.y0 && y < a.y1;
    if (console || (shown->pointer && pointer_at(*shown, x, y))) return original_palette[p];
    if (shown->scanlines.mode == SCANLINES_OFF) return screen_colors[p];
    color_t scratch[16];
    return row_colors(&shown->scanlines, screen_colors, y, scratch)[p];
}

static palidx_t screen_pixel(const palidx_t* screen, uint8_t mode, uint8_t x, uint8_t y) {
    uint8_t sx = x, sy = y;
    if (mode & 0x80) {
        switch (mode & 7) {
            case 1: sx = 127 - x; break;
            case 2: sy = 127 - y; break;
            case 3: case 6: sx = 127 - x; sy = 127 - y; break;
            // rotated clockwise by 90 and 270 degrees
            case 5: sx = y; sy = 127 - x; break;
            case 7: sx = 127 - y; sy = x; break;
        }
    } else if (mode & 4) {
        if ((mode & 1) && x >= 64) sx = 127 - x;
        if ((mode & 2) && y >= 64) sy = 127 - y;
    } else {
        if (mode & 1) sx = x / 2;
        if (mode & 2) sy = y / 2;
    }
    palidx_t pair = screen[sy * SCREEN_WIDTH / 2 + sx / 2];
    return sx & 1 ? pair >> 4 : pair & 0x0f;
}

palidx_t get_pixel(uint8_t x, uint8_t y) {
    if (x&0x1) {
        return (draw_target[(y*SCREEN_WIDTH/2+x/2)] & 0xf0) >> 4;
    } else {
        return (draw_target[(y*SCREEN_WIDTH/2+x/2)] & 0x0f);
    }
}

// one print call's state; pico-8 starts every print from the defaults
typedef struct {
    int16_t home_x, home_y;     // where \n, \r and \^g return to
    int16_t x, y;
    int16_t right;              // the furthest x drawn to, which print returns
    uint8_t fg, bg;
    bool has_bg;
    uint8_t scale_x, scale_y;   // 2 for \^w (wide) and \^t (tall)
    bool invert;
    bool custom_font;           // \14: glyphs from the font poked at 0x5600
    int16_t char_w, char_h;     // \^x, \^y override the font's sizes when set
    int16_t char_w2;            // the width of glyphs from 128 on, when set
    int16_t tab_w;
    int16_t offset_x, offset_y; // where glyphs are drawn relative to the cursor
    int8_t outline;             // \^o: the outline's color, or -1 for none
    uint8_t outline_around;     // which of the 8 neighbours of each pixel the outline covers
    bool outline_only;          // \^o!: the outline without the glyph inside it
    bool underline;             // \^u
    // "\^$" and "\^r": a glyph that would end past wrap_right starts the next line instead
    bool wrap;
    int16_t wrap_right;
    // print at the cursor scrolls the screen up instead of going past its bottom
    bool scroll;
} PrintState;

// a parameter character: 0-9 then a-z for 10-35, which is how control codes take numbers
static int16_t print_param(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    return 0;
}

static uint16_t print_hex(const uint8_t* s, uint16_t len, uint16_t* i, uint8_t digits) {
    uint16_t value = 0;
    for (uint8_t d = 0; d < digits && *i < len; d++) {
        uint8_t c = s[(*i)++];
        value = value * 16 + (c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
    }
    return value;
}

// a custom font whose flags (0x5605) ask for it adjusts each glyph from 16 on by a nibble from 0x5608, low nibble
// first: bits 0-2 add 0, 1, 2, 3, -4, -3, -2 or -1 to its width, and bit 3 draws it a pixel higher
typedef struct {
    int8_t width;
    int8_t raise;
} GlyphAdjustment;

static GlyphAdjustment glyph_adjustment(const PrintState* ps, uint8_t c) {
    if (!ps->custom_font || !(*ram_byte(0x5605) & 0x1) || c < 16) return (GlyphAdjustment){0, 0};
    uint8_t byte = *ram_byte(0x5608 + (c - 16) / 2);
    uint8_t nibble = (c - 16) % 2 ? byte >> 4 : byte & 0xf;
    return (GlyphAdjustment){.width = (int8_t)((nibble & 0x7) ^ 0x4) - 4, .raise = nibble >> 3};
}

static int16_t glyph_width(const PrintState* ps, uint8_t c) {
    int16_t adjust = glyph_adjustment(ps, c).width;
    if (c >= 128 && ps->char_w2) return ps->char_w2 + adjust;
    if (ps->char_w) return ps->char_w + adjust;
    if (ps->custom_font) return *ram_byte(c < 128 ? 0x5600 : 0x5601) + adjust;
    // the built-in font's glyphs from 0x80 on are twice as wide
    return c < 128 ? 4 : 8;
}

static int16_t line_height(const PrintState* ps) {
    if (ps->char_h) return ps->char_h * ps->scale_y;
    return (ps->custom_font ? *ram_byte(0x5602) : 6) * ps->scale_y;
}

// whether a glyph covers a pixel, given relative to where it's drawn and after scaling
static bool print_lit(const PrintState* ps, const uint8_t rows[8], int16_t w, int16_t h, int16_t px, int16_t py) {
    if (px < 0 || py < 0) return false;
    int16_t col = px / ps->scale_x, row = py / ps->scale_y;
    if (col >= w || col >= 8 || row >= h || row >= 8) return false;
    return (rows[row] >> col & 1) != ps->invert;
}

// a glyph's lit pixels drawn in one color, each scaled by the wide and tall modes and moved by dx, dy; an outline
// only lands outside the glyph, so with \^o! its inside stays as it was
static void print_mask(const PrintState* ps, int16_t x, int16_t y, const uint8_t rows[8], int16_t w, int16_t h,
                       int16_t dx, int16_t dy, uint8_t color) {
    bool outline = dx != 0 || dy != 0;
    if (ps->scale_x == 1 && ps->scale_y == 1) {
        // unscaled, a glyph row's lit pixels are a byte, and an outline's are those of the row it's moved from shifted
        // into place, less the glyph's own, so only the pixels drawn are visited
        int16_t rows_lit = MIN(h, 8);
        uint8_t columns = w >= 8 ? 0xff : (1 << MAX(w, 0)) - 1;
        uint8_t lit[8];
        for (int16_t r = 0; r < 8; r++) lit[r] = r < rows_lit ? (rows[r] ^ (ps->invert ? 0xff : 0)) & columns : 0;
        uint8_t c = pal_map[color];
        ClipBounds clip = clip_bounds();
        for (int16_t py = 0; py < rows_lit; py++) {
            int16_t sy = y + py + dy;
            if (sy < clip.y0 || sy >= clip.y1) continue;
            uint8_t drawn = lit[py];
            if (outline) {
                int16_t from = py + dy;
                uint8_t covered = from >= 0 && from < 8 ? lit[from] : 0;
                drawn &= ~(dx >= 0 ? covered >> dx : covered << -dx);
            }
            for (; drawn; drawn &= drawn - 1) {
                int16_t sx = x + __builtin_ctz(drawn) + dx;
                if (sx >= clip.x0 && sx < clip.x1) plot(sx, sy, c);
            }
        }
        return;
    }
    for (int16_t py = 0; py < MIN(h, 8) * ps->scale_y; py++) {
        for (int16_t px = 0; px < MIN(w, 8) * ps->scale_x; px++) {
            if (!print_lit(ps, rows, w, h, px, py)) continue;
            if (outline && print_lit(ps, rows, w, h, px + dx, py + dy)) continue;
            guarded_put_pixel(x + px + dx, y + py + dy, color);
        }
    }
}

// an 8x8 one-bit image, a byte per row with bit 0 on the left, as custom fonts and \^: store them: its outline
// first, one pixel out in each chosen direction whatever the scale, then the image over it
static void print_bits(const PrintState* ps, int16_t x, int16_t y, const uint8_t rows[8], int16_t w, int16_t h) {
    if (ps->outline >= 0) {
        // the neighbours in reading order from the top left, skipping the pixel itself
        static const int8_t around[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}};
        for (uint8_t n = 0; n < 8; n++) {
            if (ps->outline_around >> n & 1) print_mask(ps, x, y, rows, w, h, around[n][0], around[n][1], ps->outline);
        }
        if (ps->outline_only) return;
    }
    print_mask(ps, x, y, rows, w, h, 0, 0, ps->fg);
}

// the built-in font as a bitmask per glyph row, bit 0 on the left, so plain text only visits a glyph's set
// pixels instead of its whole 8x6 cell; the font never changes once loaded
static uint8_t font_rows[256][6];

void font_rows_init(void) {
    for (uint16_t c = 0; c < 256; c++) {
        uint16_t cell = (c / 16) * 8 * 128 + (c % 16) * 8;
        for (uint8_t row = 0; row < 6; row++) {
            uint8_t bits = 0;
            for (uint8_t col = 0; col < 8; col++) {
                if (font_image.pixels[cell + row * 128 + col] != 0) bits |= 1 << col;
            }
            font_rows[c][row] = bits;
        }
    }
}

// \^u: a line one pixel under the text, across the glyph's cell
static void print_underline(const PrintState* ps, int16_t advance) {
    if (!ps->underline) return;
    fill_span(ps->x - 1, ps->x + advance - 1, ps->y + line_height(ps), ps->fg);
}

// the lowest a line printed at the cursor ends: lines go no further down than this, and a line that would end past
// the screen scrolls the screen up until it ends here
#define PRINT_BOTTOM 122
// how far a line that went under PRINT_BOTTOM scrolls the screen, whatever its height
#define PRINT_SCROLL_STEP 6

// Moves what's inside the clip up n rows, as pico-8's print scrolls: the rows that come in from under the screen are
// color 0, and the draw palette and fill pattern don't apply.
static void print_scroll(int16_t n) {
    ClipBounds clip = clip_bounds();
    for (int16_t y = clip.y0; y < clip.y1; y++) {
        int16_t from = y + n;
        for (int16_t x = clip.x0; x < clip.x1; x++) plot(x, y, from < SCREEN_HEIGHT ? get_pixel(x, from) : 0);
    }
}

static void print_newline(PrintState* ps) {
    ps->x = ps->home_x;
    ps->y += line_height(ps);
    if (!ps->scroll || ps->y <= PRINT_BOTTOM) return;
    print_scroll(PRINT_SCROLL_STEP);
    ps->y -= PRINT_SCROLL_STEP;
}

// before a glyph: the line it's on, when it would go past the screen's bottom, scrolls up to end at PRINT_BOTTOM
static void print_room(PrintState* ps) {
    int16_t h = line_height(ps);
    if (!ps->scroll || ps->y + h <= SCREEN_HEIGHT) return;
    print_scroll(ps->y + h - PRINT_BOTTOM);
    ps->y = PRINT_BOTTOM - h;
}

static CACHE_PROOF void print_glyph(PrintState* ps, uint8_t c) {
    int16_t advance = glyph_width(ps, c) * ps->scale_x;
    if (ps->has_bg) {
        for (int16_t y = ps->y - 1; y < ps->y + line_height(ps); y++) fill_span(ps->x - 1, ps->x + advance - 1, y, ps->bg);
    }
    if (!ps->custom_font && ps->scale_x == 1 && ps->scale_y == 1 && !ps->invert && ps->outline < 0
            && !ps->offset_x && !ps->offset_y) {
        uint8_t color = pal_map[ps->fg];
        ClipBounds clip = clip_bounds();
        for (uint8_t row = 0; row < 6; row++) {
            int16_t y = ps->y + row;
            if (y < clip.y0 || y >= clip.y1) continue;
            for (uint8_t bits = font_rows[c][row]; bits; bits &= bits - 1) {
                int16_t x = ps->x + __builtin_ctz(bits);
                if (x >= clip.x0 && x < clip.x1) plot(x, y, color);
            }
        }
        print_underline(ps, advance);
        ps->x += advance;
        ps->right = MAX(ps->right, ps->x);
        return;
    }
    int16_t x = ps->x + ps->offset_x, y = ps->y + ps->offset_y;
    if (ps->custom_font) {
        uint8_t rows[8];
        memcpy(rows, ram_byte(0x5600 + c * 8), sizeof(rows));
        int16_t ox = (int8_t)*ram_byte(0x5603), oy = (int8_t)*ram_byte(0x5604) - glyph_adjustment(ps, c).raise;
        // only the font's height of rows is drawn, and at most 8 columns
        print_bits(ps, x + ox * ps->scale_x, y + oy * ps->scale_y, rows, MIN(glyph_width(ps, c), 8), *ram_byte(0x5602));
    } else {
        // the built-in font is a sprite sheet with one 8x8 cell per code; a glyph covers its width, which invert
        // fills around it
        uint8_t rows[8] = {0};
        memcpy(rows, font_rows[c], 6);
        print_bits(ps, x, y, rows, glyph_width(ps, c), 6);
    }
    print_underline(ps, advance);
    ps->x += advance;
    ps->right = MAX(ps->right, ps->x);
}

// \^ commands; returns false when the rest of the string was consumed
static bool print_command(PrintState* ps, const uint8_t* s, uint16_t len, uint16_t* i) {
    if (*i >= len) return false;
    uint8_t cmd = s[(*i)++];
    bool on = true;
    if (cmd == '-') {
        if (*i >= len) return false;
        cmd = s[(*i)++];
        on = false;
    }
    switch (cmd) {
        case 'w': ps->scale_x = on ? 2 : 1; return true;
        case 't': ps->scale_y = on ? 2 : 1; return true;
        case 'p': ps->scale_x = ps->scale_y = on ? 2 : 1; return true;
        case 'i': ps->invert = on; return true;
        case '#': ps->has_bg = on; return true;
        case 'u': ps->underline = on; return true;
        case '$': ps->wrap = on; return true;
        case 'r':
            if (*i < len) {
                ps->wrap_right = print_param(s[(*i)++]) * 4;
                ps->wrap = true;
            }
            return true;
        // stripes and borders aren't drawn; their switches are still consumed
        case '=': case 'b': return true;
        case 'o': {
            if (!on) {
                ps->outline = -1;
                return true;
            }
            // the color, "$" for the current one or "!" for the current one around an empty glyph, then which
            // neighbours as two hex digits
            if (*i >= len) return false;
            uint8_t color = s[(*i)++];
            ps->outline_only = color == '!';
            ps->outline = (color == '$' || color == '!') ? ps->fg : print_param(color) & 0xf;
            ps->outline_around = print_hex(s, len, i, 2);
            return true;
        }
        case 'g': ps->x = ps->home_x; ps->y = ps->home_y; return true;
        case 'h': ps->home_x = ps->x; ps->home_y = ps->y; return true;
        case 'c': if (*i < len) gfx_cls(print_param(s[(*i)++]) & 0xf); return true;
        case 'j':
            if (*i + 1 >= len) return false;
            ps->x = print_param(s[*i]) * 4;
            ps->y = print_param(s[*i + 1]) * 4;
            *i += 2;
            return true;
        case 'x': if (*i < len) ps->char_w = print_param(s[(*i)++]); return true;
        case 'y': if (*i < len) ps->char_h = print_param(s[(*i)++]); return true;
        case 's': if (*i < len) ps->tab_w = print_param(s[(*i)++]) * 4; return true;
        // delays and frame skips only pace printing across frames
        case 'd': if (*i < len) (*i)++; return true;
        case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8': case '9': return true;
        case '!': {
            // pokes the rest of the string, byte for byte, from the address; carts install fonts this way
            uint16_t addr = print_hex(s, len, i, 4);
            while (*i < len) mem_write(addr++, s[(*i)++]);
            return false;
        }
        case '@': {
            uint16_t addr = print_hex(s, len, i, 4);
            uint16_t count = print_hex(s, len, i, 4);
            for (uint16_t n = 0; n < count && *i < len; n++) mem_write(addr++, s[(*i)++]);
            return true;
        }
        case ':': case '.': {
            uint8_t rows[8] = {0};
            for (uint8_t r = 0; r < 8; r++) rows[r] = cmd == ':' ? print_hex(s, len, i, 2) : (*i < len ? s[(*i)++] : 0);
            print_bits(ps, ps->x, ps->y, rows, 8, 8);
            ps->x += 8 * ps->scale_x;
            ps->right = MAX(ps->right, ps->x);
            return true;
        }
    }
    return true;
}

typedef enum { PRINT_RAN_OUT, PRINT_TERMINATED } PrintStop;

// where a cart's print draws: at the position it was given, or at the cursor, which can scroll the screen
typedef enum { PRINT_PLACED, PRINT_AT_CURSOR } PrintPlace;

// what a cart's print leaves: the furthest x drawn to, which print returns, and where the cursor goes, all on screen
typedef struct {
    int16_t right;
    int16_t x, y;
} PrintEnd;

// Prints P8SCII: control codes below 0x10 change the cursor, colors and modes; everything else is a glyph. Says
// whether the text ended with \0, which leaves the cursor where printing stopped.
static PrintStop print_chars(PrintState* ps, const uint8_t* s, uint16_t len) {
    uint16_t repeat = 1;
    uint16_t i = 0;
    while (i < len) {
        uint8_t c = s[i++];
        if (c >= 0x10) {
            for (uint16_t n = 0; n < repeat; n++) {
                int16_t advance = glyph_width(ps, c) * ps->scale_x;
                if (ps->wrap && ps->x + advance > ps->wrap_right && ps->x > ps->home_x) print_newline(ps);
                print_room(ps);
                print_glyph(ps, c);
            }
            repeat = 1;
            continue;
        }
        switch (c) {
            case 0: return PRINT_TERMINATED;
            case 1: if (i < len) repeat = print_param(s[i++]); break;               // \*
            case 2: if (i < len) { ps->bg = print_param(s[i++]) & 0xf; ps->has_bg = true; } break;   // \#
            case 3: if (i < len) ps->x += print_param(s[i++]) - 16; break;          // \-
            case 4: if (i < len) ps->y += print_param(s[i++]) - 16; break;          // \|
            case 5:                                                                 // \+
                if (i + 1 >= len) return PRINT_RAN_OUT;
                ps->x += print_param(s[i]) - 16;
                ps->y += print_param(s[i + 1]) - 16;
                i += 2;
                break;
            case 6: if (!print_command(ps, s, len, &i)) return PRINT_RAN_OUT; break;   // \^
            case 7:                                                                 // \a: sound, which print doesn't play
                while (i < len && s[i] != ' ') i++;
                break;
            case 8: ps->x -= glyph_width(ps, ' ') * ps->scale_x; break;            // \b
            // \t: the stops are multiples of the tab width from x 0, not from where the print began, and the
            // division truncates, so every x from -2 widths up to 0 goes to 0
            case 9: ps->x = (ps->x + ps->tab_w) / ps->tab_w * ps->tab_w; break;
            case 10: print_newline(ps); break;
            case 11: {                                                              // \v: decorates the last glyph
                if (i + 1 >= len) return PRINT_RAN_OUT;
                int16_t offset = print_param(s[i]);
                uint8_t mark = s[i + 1];
                i += 2;
                int16_t saved_x = ps->x, saved_y = ps->y;
                ps->x -= glyph_width(ps, mark) * ps->scale_x;
                ps->x += offset % 4 - 2;
                ps->y += offset / 4 - 8;
                print_glyph(ps, mark);
                ps->x = saved_x;
                ps->y = saved_y;
                break;
            }
            case 12: if (i < len) ps->fg = print_param(s[i++]) & 0xf; break;      // \f
            case 13: ps->x = ps->home_x; break;
            case 14: ps->custom_font = true; break;
            case 15: ps->custom_font = false; break;
        }
    }
    return PRINT_RAN_OUT;
}

// a print starting at x, y with \n going back to home_x, from the defaults and the attributes poked at 0x5f58..0x5f5b
static PrintState print_start(int16_t x, int16_t y, int16_t home_x, uint8_t color) {
    PrintState ps = {.home_x = home_x, .home_y = y, .x = x, .y = y, .right = x, .fg = color & 0xf,
                     .scale_x = 1, .scale_y = 1, .tab_w = 16, .outline = -1, .wrap_right = SCREEN_WIDTH};
    // bit 0 turns the attributes on
    uint8_t attributes = *ram_byte(0x5f58);
    if (!(attributes & 0x01)) return ps;
    ps.scale_x = attributes & 0x04 ? 2 : 1;
    ps.scale_y = attributes & 0x08 ? 2 : 1;
    ps.has_bg = attributes & 0x10;
    ps.invert = attributes & 0x20;
    ps.custom_font = attributes & 0x80;
    uint8_t sizes = *ram_byte(0x5f59), widths = *ram_byte(0x5f5a), offsets = *ram_byte(0x5f5b);
    // a nibble of 0 keeps the font's own size
    if (sizes & 0x0f) ps.char_w = sizes & 0x0f;
    if (sizes >> 4) ps.char_h = sizes >> 4;
    if (widths & 0x0f) ps.char_w2 = widths & 0x0f;
    if (widths >> 4) ps.tab_w = (widths >> 4) * 4;
    ps.offset_x = offsets & 0x0f;
    ps.offset_y = offsets >> 4;
    return ps;
}

// the console's own text: no wrapping or scrolling, whatever the cart set
void _print(const char* text, uint16_t len, int16_t x, int16_t y, int16_t paletteIdx) {
    drawstate.pen_color = paletteIdx;
    PrintState ps = print_start(x, y, x, paletteIdx);
    print_chars(&ps, (const uint8_t*)text, len);
}

// A cart's print, in screen coordinates: at its position, or at the cursor with \n going back to home_x, the left
// margin. Unless the text ends with \0 or 0x5f36 says otherwise, the cursor goes on to the next line.
PrintEnd print_cart(const char* text, uint16_t len, int16_t x, int16_t y, int16_t home_x, uint8_t color, PrintPlace place) {
    drawstate.pen_color = color;
    PrintState ps = print_start(x, y, home_x, color);
    ps.wrap = feature_on(FEATURE_PRINT_WRAP);
    ps.scroll = place == PRINT_AT_CURSOR && !feature_on(FEATURE_PRINT_NO_SCROLL);
    PrintStop stop = print_chars(&ps, (const uint8_t*)text, len);
    if (stop == PRINT_RAN_OUT && !feature_on(FEATURE_PRINT_NO_NEWLINE)) print_newline(&ps);
    return (PrintEnd){.right = ps.right, .x = ps.x, .y = ps.y};
}

// pico-8's line, read back from pico-8 drawing many: it walks the longer axis from the end where that's smaller, a
// pixel a step, and on the other axis keeps a 16.16 position that starts half a pixel in. The step is the difference
// over the length, its magnitude rounded down, except going up the screen along x where it's rounded up. A position
// exactly on the clip's low edge on that axis isn't drawn. Where the line passes halfway between two pixels all this
// picks the one pico-8 does, which Bresenham's doesn't always.
void gfx_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, const palidx_t color) {
    // nothing to draw when both ends are past the same screen edge, however long the line
    if ((x0 < 0 && x1 < 0) || (y0 < 0 && y1 < 0)) return;
    if (y0 == y1) {
        shape_span(MIN(x0, x1), MAX(x0, x1), y0, color);
        return;
    }
    if ((x0 >= SCREEN_WIDTH && x1 >= SCREEN_WIDTH) || (y0 >= SCREEN_HEIGHT && y1 >= SCREEN_HEIGHT)) return;
    // ends can be a full int16 range apart, which the differences must hold
    int32_t dx = (int32_t)x1 - x0, dy = (int32_t)y1 - y0;
    bool x_major = abs(dx) >= abs(dy);
    bool reversed = x_major ? dx < 0 : dy < 0;
    int32_t major0 = x_major ? (reversed ? x1 : x0) : (reversed ? y1 : y0);
    int32_t minor0 = x_major ? (reversed ? y1 : y0) : (reversed ? x1 : x0);
    int32_t length = abs(x_major ? dx : dy);
    int32_t minor_d = (x_major ? dy : dx) * (reversed ? -1 : 1);
    int64_t scaled = (int64_t)abs(minor_d) << 16;
    int64_t magnitude = scaled / length + (x_major && minor_d < 0 && scaled % length != 0);
    int64_t step = minor_d < 0 ? -magnitude : magnitude;
    int64_t start = (int64_t)minor0 * 65536 + 0x8000;
    // only the steps whose pixel is inside the clip along the longer axis are walked
    ClipBounds clip = clip_bounds();
    int32_t first = MAX((x_major ? clip.x0 : clip.y0) - major0, 0);
    int32_t last = MIN((x_major ? clip.x1 : clip.y1) - 1 - major0, length);
    int64_t minor_low = (int64_t)(x_major ? clip.y0 : clip.x0) << 16;
    if (inverting || drawstate.fill_pattern != 0 || (drawstate.fill_value & FILL_SECONDARY_GLOBALLY)) {
        for (int32_t t = first; t <= last; t++) {
            int64_t position = start + t * step;
            if (position <= minor_low) continue;
            int16_t major = (int16_t)(major0 + t);
            int16_t minor = (int16_t)(position >> 16);
            if (x_major) shape_pixel(major, minor, color);
            else shape_pixel(minor, major, color);
        }
        return;
    }
    // without a pattern every pixel is the same color, and the walk already keeps the longer axis inside the clip
    uint8_t c = pal_map[color];
    int16_t minor_high = x_major ? clip.y1 : clip.x1;
    for (int32_t t = first; t <= last; t++) {
        int64_t position = start + t * step;
        if (position <= minor_low) continue;
        int16_t major = (int16_t)(major0 + t);
        int16_t minor = (int16_t)(position >> 16);
        if (minor >= minor_high) continue;
        if (x_major) plot(major, minor, c);
        else plot(minor, major, c);
    }
}

// Which tiles map() and tline() draw, from their layer argument as pico-8 0.2.7 reads it: 0 draws every tile, and any
// other number the tiles whose flags share a bit with its low byte, so 0x90 draws a tile flagged 0x10 and 0x100 none
typedef enum { LAYER_EVERY_TILE, LAYER_FLAGGED_TILES } LayerKind;
typedef struct {
    LayerKind kind;
    uint8_t flags;
} MapLayer;

static MapLayer map_layer(int16_t argument) {
    if (argument == 0) return (MapLayer){LAYER_EVERY_TILE, 0};
    return (MapLayer){LAYER_FLAGGED_TILES, argument & 0xff};
}

static inline bool layer_draws(MapLayer layer, uint8_t sprite) {
    return layer.kind == LAYER_EVERY_TILE || (graphics.game.flags[sprite] & layer.flags) != 0;
}

// the sprite map() and tline() take for an empty cell, or none when 0x5f36 has them draw sprite 0 too
#define NO_EMPTY_SPRITE -1

static int16_t empty_sprite(void) {
    return feature_on(FEATURE_SPRITE_ZERO) ? NO_EMPTY_SPRITE : 0;
}

// tline's sampling: a position in cells, as 16.16, wraps within these many cells (0x5f38, 0 meaning 256) and then
// moves by an offset (0x5f3a)
typedef struct {
    uint32_t wrap_x, wrap_y;
    int32_t offset_x, offset_y;
    MapLayer layer;
    int16_t empty;
    const uint8_t* lut;
    // the sprites' sheet when it is packed (see sprite_source_packed), NULL for the cart's own unpacked
    const uint8_t* packed;
} TlineMap;

static inline __attribute__((always_inline)) TlineMap tline_map(MapLayer layer) {
    TlineMap map = {
        .wrap_x = ((*ram_byte(TLINE_WRAP) ?: 256) << 16) - 1,
        .wrap_y = ((*ram_byte(TLINE_WRAP + 1) ?: 256) << 16) - 1,
        .offset_x = *ram_byte(TLINE_OFFSET) << 16,
        .offset_y = *ram_byte(TLINE_OFFSET + 1) << 16,
        .layer = layer,
        .empty = empty_sprite(),
        .lut = draw_colors(),
        .packed = gfx_window,
    };
    return map;
}

// Where a line is in the map: the cell it last sampled and that cell's sprite. A line steps through a cell over
// several pixels, so the cell is looked up only when the line reaches another.
typedef struct {
    int32_t cell_x, cell_y;
    const uint8_t* texels;
} TlineCursor;

// no cell yet: -1, -1 is off the map, which has no sprite anyway
#define TLINE_CURSOR_START ((TlineCursor){-1, -1, NULL})

// how the sprites tline reads are kept: the cart's own sheet unpacked, or a sheet packed as TlineMap.packed is
typedef enum { SHEET_UNPACKED, SHEET_PACKED } SheetForm;

// the color at the map position through the draw palette, or SPRITE_TRANSPARENT for nothing
static inline __attribute__((always_inline)) uint8_t tline_texel(const TlineMap* map, TlineCursor* cursor, uint32_t mx,
                                                                 uint32_t my, SheetForm form) {
    int32_t px = (int32_t)((mx & map->wrap_x) + map->offset_x) >> 13;
    int32_t py = (int32_t)((my & map->wrap_y) + map->offset_y) >> 13;
    int32_t cx = px >> 3, cy = py >> 3;
    if (cx != cursor->cell_x || cy != cursor->cell_y) {
        cursor->cell_x = cx;
        cursor->cell_y = cy;
        cursor->texels = NULL;
        // negative cells are past the map's width and height as unsigned ones
        if ((uint32_t)cx < map_layout.width && (uint32_t)cy < map_layout.height) {
            uint8_t sprite = map_cell(cx, cy);
            if (sprite != map->empty && layer_draws(map->layer, sprite)) {
                cursor->texels = form == SHEET_PACKED ? &map->packed[(sprite / 16) * 8 * 64 + (sprite % 16) * 4]
                                                      : &graphics.game.sprite_data[(sprite / 16) * 8 * 128 + (sprite % 16) * 8];
            }
        }
    }
    if (cursor->texels == NULL) return SPRITE_TRANSPARENT;
    if (form == SHEET_UNPACKED) return map->lut[cursor->texels[(py & 7) * 128 + (px & 7)]];
    uint8_t pair = cursor->texels[(py & 7) * 64 + (px & 7) / 2];
    return map->lut[px & 1 ? pair >> 4 : pair & 0xf];
}

// a run of a line's steps, first to last; empty when first > last
typedef struct {
    int32_t first, last;
} StepRange;

// how far a coordinate going from c0 in direction s has moved when it's within [lo, hi_excl)
static StepRange moves_within(int16_t c0, int16_t s, int16_t lo, int16_t hi_excl) {
    if (s > 0) return (StepRange){lo - c0, hi_excl - 1 - c0};
    return (StepRange){c0 - (hi_excl - 1), c0 - lo};
}

// The steps after which the line has moved lo to hi along its minor axis: after k steps it has moved
// (2k * minor + major) / (2 * major), which never decreases, so they're a run.
// The ESP32 divides 32-bit integers in hardware but 64-bit ones in a library routine many times slower, and a cart
// drawing a line a piece at a time divides for every piece; a line's numerators only need 64 bits past tens of
// thousands of pixels.
static uint32_t line_divide(uint64_t numerator, uint32_t denominator) {
    if (numerator <= UINT32_MAX) return (uint32_t)numerator / denominator;
    return (uint32_t)(numerator / denominator);
}

static StepRange minor_steps(int32_t major, int32_t minor, StepRange moved) {
    if (moved.last < 0 || moved.last < moved.first) return (StepRange){0, -1};
    if (minor == 0) return moved.first <= 0 ? (StepRange){0, INT32_MAX} : (StepRange){0, -1};
    // it moves at most minor along it, by the last step
    if (moved.first > minor) return (StepRange){0, -1};
    if (moved.last >= minor) moved.last = minor;
    uint32_t first = moved.first <= 0 ? 0 : line_divide((uint64_t)2 * major * moved.first - major + 2 * minor - 1, 2 * minor);
    uint32_t last = moved.last == minor ? (uint32_t)major
                                        : line_divide((uint64_t)2 * major * (moved.last + 1) - major + 2 * minor - 1, 2 * minor) - 1;
    return (StepRange){(int32_t)first, (int32_t)last};
}

// any line, screen coordinates already past the camera
void tline_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint32_t mx, uint32_t my, uint32_t mdx, uint32_t mdy,
                const TlineMap* map) {
    int16_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int16_t dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    const ClipBounds clip = drawstate.clip;
    // Carts draw a long line a piece at a time under a narrow clip, so only the steps whose pixels are inside it are
    // walked: the line moves a pixel a step along its major axis, and how far along its minor axis is known too.
    const bool x_major = dx >= -dy;
    const int32_t major = x_major ? dx : -dy, minor = x_major ? -dy : dx;
    StepRange moved_x = moves_within(x0, sx, clip.x0, clip.x1), moved_y = moves_within(y0, sy, clip.y0, clip.y1);
    StepRange along = x_major ? moved_x : moved_y;
    StepRange across = minor_steps(major, minor, x_major ? moved_y : moved_x);
    int32_t first = MAX(MAX(along.first, across.first), 0);
    int32_t last = MIN(MIN(along.last, across.last), major);
    if (first > last) return;
    int32_t moved_minor = minor == 0 ? 0 : (int32_t)line_divide((uint64_t)2 * first * minor + major, 2 * major);
    int32_t nx = x_major ? first : moved_minor, ny = x_major ? moved_minor : first;
    int16_t x = x0 + sx * nx, y = y0 + sy * ny;
    int16_t err = (int16_t)(dx + dy + nx * dy + ny * dx);
    mx += (uint32_t)first * mdx;
    my += (uint32_t)first * mdy;
    const bool patterned = drawstate.fill_value & FILL_SPRITES;
    const SheetForm form = map->packed != NULL ? SHEET_PACKED : SHEET_UNPACKED;
    TlineCursor cursor = TLINE_CURSOR_START;
    for (int32_t k = first;; k++) {
        uint8_t c = tline_texel(map, &cursor, mx, my, form);
        if (c != SPRITE_TRANSPARENT && patterned) plot_secondary(x, y, c);
        else if (c != SPRITE_TRANSPARENT) plot(x, y, c);
        if (k == last) break;
        int16_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x += sx; }
        if (e2 <= dx) { err += dx; y += sy; }
        mx += mdx;
        my += mdy;
    }
}

// the sprite pixels of the map cell a position is in, from the sprite's top left, or NULL when the cell draws nothing
static inline __attribute__((always_inline)) const uint8_t* tline_cell_texels(const TlineMap* map, uint32_t mx,
                                                                              uint32_t my) {
    uint32_t cx = ((mx & map->wrap_x) + map->offset_x) >> 16;
    uint32_t cy = ((my & map->wrap_y) + map->offset_y) >> 16;
    if (cx >= map_layout.width || cy >= map_layout.height) return NULL;
    uint8_t sprite = map_cell(cx, cy);
    if (sprite == map->empty || !layer_draws(map->layer, sprite)) return NULL;
    return &graphics.game.sprite_data[(sprite / 16) * 8 * 128 + (sprite % 16) * 8];
}

// how many steps of d a 16.16 position u takes before it reaches another whole cell; at least 1
static uint32_t steps_in_cell(uint32_t u, uint32_t d) {
    if (d == 0) return UINT32_MAX;
    if ((int32_t)d > 0) return (0x10000 - (u & 0xffff) + d - 1) / d;
    uint32_t back = -(int32_t)d;
    return ((u & 0xffff) + 1 + back - 1) / back;
}

// a row's or column's samples in screen order: the colors through the draw palette, SPRITE_TRANSPARENT for nothing
static inline __attribute__((always_inline)) void tline_row_samples(int16_t count, int16_t step, uint32_t mx, uint32_t my, uint32_t mdx, uint32_t mdy,
                              const TlineMap* map, uint8_t* colors) {
    // The wrap and the offset are whole cells, so a position stays in its cell, wrapped or not, until it reaches
    // another whole cell; the row goes a run at a time, looking up each run's sprite once, and within a run a texel
    // is just the position's pixel in that sprite.
    TlineCursor cursor = TLINE_CURSOR_START;
    // samples go in screen order, so a row drawn right to left fills them from the end
    uint8_t* out = step > 0 ? colors : colors + count - 1;
    int16_t k = 0;
    while (k < count) {
        uint32_t run = MIN(MIN(steps_in_cell(mx, mdx), steps_in_cell(my, mdy)), (uint32_t)(count - k));
        *out = tline_texel(map, &cursor, mx, my, SHEET_UNPACKED);
        out += step;
        const uint8_t* texels = cursor.texels;
        uint32_t ux = mx + mdx, uy = my + mdy;
        for (uint32_t n = 1; n < run; n++, ux += mdx, uy += mdy, out += step) {
            *out = texels ? map->lut[texels[(uy >> 13 & 7) * 128 + (ux >> 13 & 7)]] : SPRITE_TRANSPARENT;
        }
        k += run;
        mx += run * mdx;
        my += run * mdy;
    }
}

// colors through the draw palette onto the screen from x, SPRITE_TRANSPARENT for nothing: two pixels share a byte, so a
// pair both drawn is one store
static inline __attribute__((always_inline)) void row_write(int16_t x, int16_t y, int16_t count, const uint8_t* colors) {
    uint8_t* row = &draw_target[y * SCREEN_WIDTH / 2];
    int16_t k = 0;
    if (x & 1) {
        if (colors[0] != SPRITE_TRANSPARENT) plot(x, y, colors[0]);
        k = 1;
    }
    for (; k + 1 < count; k += 2) {
        uint8_t left = colors[k], right = colors[k + 1];
        uint8_t* b = &row[(x + k) / 2];
        if (left != SPRITE_TRANSPARENT && right != SPRITE_TRANSPARENT) *b = left | right << 4;
        else if (left != SPRITE_TRANSPARENT) *b = (*b & 0xf0) | left;
        else if (right != SPRITE_TRANSPARENT) *b = (*b & 0x0f) | right << 4;
    }
    if (k < count && colors[k] != SPRITE_TRANSPARENT) plot(x + k, y, colors[k]);
}

// a row, which floors and textured walls drawn a line at a time are: clipped once instead of per pixel, and without
// the general line's stepping
static CACHE_PROOF __attribute__((noinline)) void tline_row(int16_t x0, int16_t x1, int16_t y, uint32_t mx,
                                                            uint32_t my, uint32_t mdx, uint32_t mdy, MapLayer layer) {
    ClipBounds clip = clip_bounds();
    if (y < clip.y0 || y >= clip.y1) return;
    int16_t step = x0 <= x1 ? 1 : -1;
    // the pixels on screen are a run of the line's, from its skip-th; a position is the start's plus that many steps
    int16_t first = step > 0 ? MAX(x0, clip.x0) : MIN(x0, clip.x1 - 1);
    int16_t last = step > 0 ? MIN(x1, clip.x1 - 1) : MAX(x1, clip.x0);
    int16_t count = (last - first) * step + 1;
    // many of the rows carts draw are off screen, which needs no map registers or palette read
    if (count <= 0) return;
    uint32_t skip = (uint32_t)((first - x0) * step);
    mx += skip * mdx;
    my += skip * mdy;
    TlineMap map = tline_map(layer);
    uint8_t colors[SCREEN_WIDTH];
    tline_row_samples(count, step, mx, my, mdx, mdy, &map, colors);
    // the leftmost pixel drawn, whichever way the row goes
    int16_t left = step > 0 ? first : first - (count - 1);
    if (!(drawstate.fill_value & FILL_SPRITES)) {
        row_write(left, y, count, colors);
        return;
    }
    // under a pattern each pixel's color depends on where it is
    for (int16_t k = 0; k < count; k++) {
        if (colors[k] != SPRITE_TRANSPARENT) plot_secondary(left + k, y, colors[k]);
    }
}

// the axis along which a column's map position moves, the other staying put
typedef enum { TLINE_ALONG_X, TLINE_ALONG_Y } TlineAxis;

// A column whose map position moves along one axis only, as textured walls' do, drawn from first count pixels in
// direction step: the other axis's texel is the column's throughout, and each pixel goes straight to the screen, its
// byte a row from the last one's and its nibble the same.
static inline __attribute__((always_inline)) void tline_column_along(TlineAxis axis, int16_t x, int16_t first,
                                                                     int16_t step, int16_t count, uint32_t mx,
                                                                     uint32_t my, uint32_t mdx, uint32_t mdy,
                                                                     const TlineMap* map) {
    uint32_t u = axis == TLINE_ALONG_Y ? my : mx;
    const uint32_t du = axis == TLINE_ALONG_Y ? mdy : mdx;
    // The cell bits of the position that stay after wrapping (0x5f38, 0 meaning 256 cells). The wrap and the offset
    // are whole cells, so two positions whose wrapped cell bits match sample one sprite.
    const uint32_t cells = (axis == TLINE_ALONG_Y ? map->wrap_y : map->wrap_x) & 0xffff0000;
    // sprite rows are 128 texels apart
    const uint32_t still = axis == TLINE_ALONG_Y ? (mx >> 13 & 7) : (my >> 13 & 7) * 128;
    const uint8_t* lut = map->lut;
    uint8_t* b = &draw_target[first * (SCREEN_WIDTH / 2) + x / 2];
    const int16_t b_step = step * (SCREEN_WIDTH / 2);
    const uint8_t keep = x & 1 ? 0x0f : 0xf0;
    const uint8_t shift = x & 1 ? 4 : 0;
    // no position's wrapped cells, which are at most 0xff
    uint32_t cell = UINT32_MAX;
    const uint8_t* texels = NULL;
    for (int16_t k = 0; k < count; k++, u += du, b += b_step) {
        if ((u & cells) != cell) {
            cell = u & cells;
            const uint8_t* sprite =
                axis == TLINE_ALONG_Y ? tline_cell_texels(map, mx, u) : tline_cell_texels(map, u, my);
            texels = sprite != NULL ? sprite + still : NULL;
        }
        if (texels == NULL) continue;
        uint8_t c = lut[texels[axis == TLINE_ALONG_Y ? (u >> 6 & 7 << 7) : (u >> 13 & 7)]];
        if (c != SPRITE_TRANSPARENT) *b = (*b & keep) | c << shift;
    }
}

// a column whose map position moves along one axis only; its own function, as the loop needs every register
static CACHE_PROOF __attribute__((noinline)) void tline_column_one_axis(int16_t x, int16_t first, int16_t step,
                                                                       int16_t count, uint32_t mx, uint32_t my,
                                                                       uint32_t mdx, uint32_t mdy,
                                                                       const TlineMap* map) {
    if (mdx == 0) tline_column_along(TLINE_ALONG_Y, x, first, step, count, mx, my, mdx, mdy, map);
    else tline_column_along(TLINE_ALONG_X, x, first, step, count, mx, my, mdx, mdy, map);
}

// a column whose map position moves along both axes, or drawn under a pattern, from first count pixels in direction
// step, sampled a cell's run at a time like a row; walls are drawn by tline_column_one_axis, so this is kept out of
// tline
static __attribute__((noinline)) void tline_column_sampled(int16_t x, int16_t first, int16_t step, int16_t count,
                                                           uint32_t mx, uint32_t my, uint32_t mdx, uint32_t mdy,
                                                           const TlineMap* map) {
    uint8_t colors[SCREEN_HEIGHT];
    tline_row_samples(count, step, mx, my, mdx, mdy, map, colors);
    int16_t top = step > 0 ? first : first - (count - 1);
    if (!(drawstate.fill_value & FILL_SPRITES)) {
        for (int16_t k = 0; k < count; k++) {
            if (colors[k] != SPRITE_TRANSPARENT) plot(x, top + k, colors[k]);
        }
        return;
    }
    for (int16_t k = 0; k < count; k++) {
        if (colors[k] != SPRITE_TRANSPARENT) plot_secondary(x, top + k, colors[k]);
    }
}

// a column, which walls drawn a line at a time are: clipped once, and sampled a cell's run at a time like a row
static void tline_column(int16_t x, int16_t y0, int16_t y1, uint32_t mx, uint32_t my, uint32_t mdx, uint32_t mdy,
                         MapLayer layer) {
    ClipBounds clip = clip_bounds();
    if (x < clip.x0 || x >= clip.x1) return;
    int16_t step = y0 <= y1 ? 1 : -1;
    int16_t first = step > 0 ? MAX(y0, clip.y0) : MIN(y0, clip.y1 - 1);
    int16_t last = step > 0 ? MIN(y1, clip.y1 - 1) : MAX(y1, clip.y0);
    int16_t count = (last - first) * step + 1;
    if (count <= 0) return;
    uint32_t skip = (uint32_t)((first - y0) * step);
    mx += skip * mdx;
    my += skip * mdy;
    TlineMap map = tline_map(layer);
    if (!(drawstate.fill_value & FILL_SPRITES) && (mdx == 0 || mdy == 0)) {
        tline_column_one_axis(x, first, step, count, mx, my, mdx, mdy, &map);
        return;
    }
    tline_column_sampled(x, first, step, count, mx, my, mdx, mdy, &map);
}

// any other line, or any line from a packed sheet; kept out of tline, whose rows and columns are what carts draw most
static __attribute__((noinline)) void tline_any(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint32_t mx,
                                                uint32_t my, uint32_t mdx, uint32_t mdy, MapLayer layer) {
    TlineMap map = tline_map(layer);
    tline_line(x0, y0, x1, y1, mx, my, mdx, mdy, &map);
}

// A line textured from the map: each pixel shows the map at (mx, my), in cells, which then moves by
// (mdx, mdy). Cells outside the 128x64 map and sprite 0 are empty, as in map().
CACHE_PROOF void tline(int16_t x0, int16_t y0, int16_t x1, int16_t y1, fix32_t mx, fix32_t my, fix32_t mdx, fix32_t mdy,
           MapLayer layer) {
    x0 -= drawstate.camera_x;
    x1 -= drawstate.camera_x;
    y0 -= drawstate.camera_y;
    y1 -= drawstate.camera_y;
    // rows and columns read the cart's own unpacked sheet a run of texels at a time; a packed one goes a pixel at a
    // time
    if (gfx_window == NULL && y0 == y1) {
        tline_row(x0, x1, y0, mx.bits, my.bits, mdx.bits, mdy.bits, layer);
        return;
    }
    if (gfx_window == NULL && x0 == x1) {
        tline_column(x0, y0, y1, mx.bits, my.bits, mdx.bits, mdy.bits, layer);
        return;
    }
    tline_any(x0, y0, x1, y1, mx.bits, my.bits, mdx.bits, mdy.bits, layer);
}

// pico-8 0.2.4's sprite sheet address register: sprites are read from the 8KB at value << 8. Besides the cart's own
// sheet, kept unpacked, that can be the screen or upper memory, which keep two pixels to a byte, left one low; carts
// draw a texture there and then sspr() it. The cart's own sheet is packed so too while it is drawn into. NULL for the
// cart's own sheet kept unpacked, and for sheets that aren't the cart's.
static const uint8_t* sprite_source_packed(const Spritesheet* s) {
    return s == &graphics.game ? gfx_window : NULL;
}

// inlined into loops made once for each kind of source, so the cart's own sheet reads as fast as before
static inline __attribute__((always_inline)) uint8_t sheet_pixel(const uint8_t* unpacked, const uint8_t* packed, uint16_t x, uint16_t y) {
    if (packed == NULL) return unpacked[y * 128 + x];
    uint8_t pair = packed[y * 64 + x / 2];
    return x & 1 ? pair >> 4 : pair & 0xf;
}

// an 8x8 sprite's rows, mirrored by the flips, which keep the sprite where it is on screen
static inline __attribute__((always_inline)) void fast_render_rows(const uint8_t* unpacked, const uint8_t* packed, const uint8_t lut[16],
        uint16_t sx, uint16_t sy, int16_t dx, int16_t dy, int16_t xmin, int16_t xmax, int16_t ymin, int16_t ymax,
        bool flip_x, bool flip_y) {
    // fillp's sprite flag is read once here: inside the loop every store to the screen could have changed it
    if (drawstate.fill_value & FILL_SPRITES) {
        for (int16_t y = ymin; y < ymax; y++) {
            for (int16_t x = xmin; x < xmax; x++) {
                uint8_t c = lut[sheet_pixel(unpacked, packed, sx + (flip_x ? 7 - x : x), sy + (flip_y ? 7 - y : y))];
                if (c != SPRITE_TRANSPARENT) plot_secondary(dx + x, dy + y, c);
            }
        }
        return;
    }
    for (int16_t y = ymin; y < ymax; y++) {
        uint8_t* row = &draw_target[(dy + y) * SCREEN_WIDTH / 2];
        int16_t x = xmin;
        // odd x is a byte's high nibble; after it, the sprite's pixels go into the screen's bytes in pairs
        if ((dx + x) & 1) {
            uint8_t c = lut[sheet_pixel(unpacked, packed, sx + (flip_x ? 7 - x : x), sy + (flip_y ? 7 - y : y))];
            if (c != SPRITE_TRANSPARENT) plot(dx + x, dy + y, c);
            x++;
        }
        for (; x + 1 < xmax; x += 2) {
            uint8_t left = lut[sheet_pixel(unpacked, packed, sx + (flip_x ? 7 - x : x), sy + (flip_y ? 7 - y : y))];
            uint8_t right = lut[sheet_pixel(unpacked, packed, sx + (flip_x ? 6 - x : x + 1), sy + (flip_y ? 7 - y : y))];
            uint8_t* b = &row[(dx + x) / 2];
            if (left != SPRITE_TRANSPARENT && right != SPRITE_TRANSPARENT) *b = left | right << 4;
            else if (left != SPRITE_TRANSPARENT) *b = (*b & 0xf0) | left;
            else if (right != SPRITE_TRANSPARENT) *b = (*b & 0x0f) | right << 4;
        }
        if (x < xmax) {
            uint8_t c = lut[sheet_pixel(unpacked, packed, sx + (flip_x ? 7 - x : x), sy + (flip_y ? 7 - y : y))];
            if (c != SPRITE_TRANSPARENT) plot(dx + x, dy + y, c);
        }
    }
}

static inline __attribute__((always_inline)) void fast_render(Spritesheet* s, uint16_t sx, uint16_t sy, int16_t x0, int16_t y0,
                                                                bool flip_x, bool flip_y) {
    // the position past the camera wraps to 16 bits as pico-8's does; how far it is from the clip can be more
    int16_t dx = x0 - drawstate.camera_x, dy = y0 - drawstate.camera_y;
    ClipBounds clip = clip_bounds();
    int32_t xmin = MAX(0, clip.x0 - dx), xmax = MIN(8, clip.x1 - dx);
    int32_t ymin = MAX(0, clip.y0 - dy), ymax = MIN(8, clip.y1 - dy);
    if (xmin >= xmax || ymin >= ymax) return;
    const uint8_t* lut = draw_colors();
    const uint8_t* packed = sprite_source_packed(s);
    if (packed != NULL) fast_render_rows(NULL, packed, lut, sx, sy, dx, dy, xmin, xmax, ymin, ymax, flip_x, flip_y);
    else fast_render_rows(s->sprite_data, NULL, lut, sx, sy, dx, dy, xmin, xmax, ymin, ymax, flip_x, flip_y);
}

void _fast_render(Spritesheet* s, uint16_t sx, uint16_t sy, int16_t x0, int16_t y0) {
    fast_render(s, sx, sy, x0, y0, false, false);
}

// map tiles and most sprites aren't flipped, so they keep a copy of the rows without the flips' selects
static void fast_render_flipped(Spritesheet* s, uint16_t sx, uint16_t sy, int16_t x0, int16_t y0, bool flip_x, bool flip_y) {
    fast_render(s, sx, sy, x0, y0, flip_x, flip_y);
}

// What a pair of sheet pixels, left one low as pico-8's memory keeps them, draws into a screen byte: its colors, and
// the nibbles it covers, none for a transparent pixel. A map tile's row is looked up a pair at a time from these rather
// than a pixel at a time and tested, which is where map() spent its time.
typedef struct {
    uint8_t colors[256];
    uint8_t covered[256];
} PairColors;

static const PairColors* pair_colors(void) {
    static uint32_t made_at = UINT32_MAX;
    static PairColors pairs;
    if (made_at == draw_colors_changes) return &pairs;
    const uint8_t* lut = draw_colors();
    for (uint16_t i = 0; i < 256; i++) {
        uint8_t left = lut[i & 0xf], right = lut[i >> 4];
        bool left_drawn = left != SPRITE_TRANSPARENT, right_drawn = right != SPRITE_TRANSPARENT;
        pairs.colors[i] = (left_drawn ? left : 0) | (right_drawn ? right << 4 : 0);
        pairs.covered[i] = (left_drawn ? 0x0f : 0) | (right_drawn ? 0xf0 : 0);
    }
    made_at = draw_colors_changes;
    return &pairs;
}

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "a tile row's pixels are packed in pairs by their place in a word");

// A whole row of a sprite on the cart's own sheet as four pairs, first pixel lowest: the sheet keeps a pixel to a byte,
// below 16, so or-ing each word with itself shifted a nibble down puts a pair in its even bytes.
static inline __attribute__((always_inline)) uint32_t sheet_row_pairs(const uint8_t* pixels) {
    uint32_t left, right;
    memcpy(&left, __builtin_assume_aligned(pixels, 8), 4);
    memcpy(&right, __builtin_assume_aligned(pixels + 4, 4), 4);
    left |= left >> 4;
    right |= right >> 4;
    return (left & 0xff) | (left >> 8 & 0xff00) | (right & 0xff) << 16 | (right << 8 & 0xff000000);
}

// Draws the rows of a map tile lying wholly between the clip's sides, at screen byte row[0] onwards. At an odd x the
// tile's pixels straddle five bytes, the first and last half covered.
static inline __attribute__((always_inline)) void map_tile_rows(const uint8_t* pixels, uint8_t* row, int16_t ymin,
                                                                  int16_t ymax, const PairColors* pairs, bool odd) {
    for (int16_t y = ymin; y < ymax; y++, pixels += 128, row += SCREEN_WIDTH / 2) {
        uint32_t pair = sheet_row_pairs(pixels);
        uint32_t colors = pairs->colors[pair & 0xff] | pairs->colors[pair >> 8 & 0xff] << 8 |
                          pairs->colors[pair >> 16 & 0xff] << 16 | (uint32_t)pairs->colors[pair >> 24] << 24;
        uint32_t covered = pairs->covered[pair & 0xff] | pairs->covered[pair >> 8 & 0xff] << 8 |
                           pairs->covered[pair >> 16 & 0xff] << 16 | (uint32_t)pairs->covered[pair >> 24] << 24;
        if (covered == 0) continue;
        uint32_t low_colors = odd ? colors << 4 : colors, low_covered = odd ? covered << 4 : covered;
        if (odd) row[4] = (row[4] & ~(covered >> 28)) | colors >> 28;
        if (low_covered == UINT32_MAX) {
            memcpy(row, &low_colors, 4);
            continue;
        }
        uint32_t screen;
        memcpy(&screen, row, 4);
        screen = (screen & ~low_covered) | low_colors;
        memcpy(row, &screen, 4);
    }
}

// How map() draws a whole tile: a pixel at a time, or a row at a time when it starts at an even or an odd x
typedef enum { TILES_BY_PIXEL, TILES_BY_ROW_AT_EVEN_X, TILES_BY_ROW_AT_ODD_X } MapTiles;

// One row of map(): its cells from cells, the map row's bytes in memory when they are all in one place, or looked up
// one at a time when cells is NULL. Tiles the clip cuts into at a side go a pixel at a time whichever way
// the rest do.
static inline __attribute__((always_inline)) void map_row_cells(const uint8_t* cells, int16_t mapX, int16_t y, int32_t ox,
        int16_t dy, int16_t ymin, int16_t ymax, int32_t cx0, int32_t cx1, MapLayer layer, int16_t empty, ClipBounds clip,
        const uint8_t* packed, const uint8_t* lut, const PairColors* pairs, MapTiles tiles) {
    for (int32_t cx = cx0; cx < cx1; cx++) {
        uint8_t sprite = cells != NULL ? cells[mapX + cx] : map_cell(mapX + cx, y);
        if (sprite == empty) continue;
        if (!layer_draws(layer, sprite)) continue;
        int16_t dx = ox + cx * 8;
        uint16_t sx = (sprite % 16) * 8, sy = (sprite / 16) * 8;
        if (tiles == TILES_BY_PIXEL || dx < clip.x0 || dx + 8 > clip.x1) {
            int16_t xmin = MAX(0, clip.x0 - dx), xmax = MIN(8, clip.x1 - dx);
            if (packed != NULL) fast_render_rows(NULL, packed, lut, sx, sy, dx, dy, xmin, xmax, ymin, ymax, false, false);
            else fast_render_rows(graphics.game.sprite_data, NULL, lut, sx, sy, dx, dy, xmin, xmax, ymin, ymax, false, false);
            continue;
        }
        map_tile_rows(&graphics.game.sprite_data[(sy + ymin) * 128 + sx],
                      &draw_target[(dy + ymin) * SCREEN_WIDTH / 2 + dx / 2], ymin, ymax, pairs,
                      tiles == TILES_BY_ROW_AT_ODD_X);
    }
}

static inline __attribute__((always_inline)) void map_cells(int16_t mapX, int16_t mapY, int32_t ox, int32_t oy, int32_t cx0,
        int32_t cx1, int32_t cy0, int32_t cy1, MapLayer layer, int16_t empty, ClipBounds clip, const uint8_t* packed,
        MapTiles tiles) {
    const uint8_t* lut = draw_colors();
    const PairColors* pairs = tiles == TILES_BY_PIXEL ? NULL : pair_colors();
    for (int32_t cy = cy0; cy < cy1; cy++) {
        int16_t dy = oy + cy * 8;
        int16_t ymin = MAX(0, clip.y0 - dy), ymax = MIN(8, clip.y1 - dy);
        int16_t y = mapY + cy;
        // the cart's own map's top half is a row of bytes; anywhere else a cell's place depends on the cell
        if (y < map_layout.own_rows) {
            map_row_cells(&map_data[y * 128], mapX, y, ox, dy, ymin, ymax, cx0, cx1, layer, empty, clip, packed,
                          lut, pairs, tiles);
        } else {
            map_row_cells(NULL, mapX, y, ox, dy, ymin, ymax, cx0, cx1, layer, empty, clip, packed, lut, pairs, tiles);
        }
    }
}

void map(int16_t mapX, int16_t mapY, int16_t screenX, int16_t screenY, int16_t cellW, int16_t cellH, MapLayer layer) {
    // only the cells inside the map that reach into the clip are visited, rather than every cell asked for
    ClipBounds clip = clip_bounds();
    // the position past the camera wraps to 16 bits as pico-8's does, as sprites' do
    int32_t ox = (int16_t)(screenX - drawstate.camera_x), oy = (int16_t)(screenY - drawstate.camera_y);
    int32_t cx0 = MAX(MAX(0, -mapX), ((clip.x0 - 8 - ox) >> 3) + 1);
    int32_t cx1 = MIN(MIN(cellW, map_layout.width - mapX), (clip.x1 - ox + 7) >> 3);
    int32_t cy0 = MAX(MAX(0, -mapY), ((clip.y0 - 8 - oy) >> 3) + 1);
    int32_t cy1 = MIN(MIN(cellH, map_layout.height - mapY), (clip.y1 - oy + 7) >> 3);
    if (cx0 >= cx1 || cy0 >= cy1) return;
    const uint8_t* packed = sprite_source_packed(&graphics.game);
    int16_t empty = empty_sprite();
    // A fill pattern on sprites goes a pixel at a time. Rows are read from the cart's own sheet only: another source
    // may be the screen being drawn to, where a row read whole before it's written could differ.
    if (packed != NULL || drawstate.fill_value & FILL_SPRITES) {
        map_cells(mapX, mapY, ox, oy, cx0, cx1, cy0, cy1, layer, empty, clip, packed, TILES_BY_PIXEL);
    } else if (ox & 1) {
        map_cells(mapX, mapY, ox, oy, cx0, cx1, cy0, cy1, layer, empty, clip, NULL, TILES_BY_ROW_AT_ODD_X);
    } else {
        map_cells(mapX, mapY, ox, oy, cx0, cx1, cy0, cy1, layer, empty, clip, NULL, TILES_BY_ROW_AT_EVEN_X);
    }
}

static inline __attribute__((always_inline)) void render_rows(const uint8_t* unpacked, const uint8_t* packed, const uint8_t lut[16],
        uint16_t sx, uint16_t sy, int16_t dx, int16_t dy, int16_t pw, int16_t ph, int16_t xmin, int16_t xmax, int16_t ymin,
        int16_t ymax, bool flip_x, bool flip_y) {
    for (int16_t y = ymin; y < ymax; y++) {
        // flipping mirrors which sprite pixel lands here, so the sprite keeps its place on screen
        uint16_t src_y = sy + (flip_y ? ph - 1 - y : y);
        for (int16_t x = xmin; x < xmax; x++) {
            uint8_t c = lut[sheet_pixel(unpacked, packed, sx + (flip_x ? pw - 1 - x : x), src_y)];
            if (c != SPRITE_TRANSPARENT) sprite_plot(dx + x, dy + y, c);
        }
    }
}

void _render(Spritesheet* s, uint16_t sx, uint16_t sy, int16_t x0, int16_t y0, int paletteIdx, bool flip_x, bool flip_y, fix32_t width, fix32_t height) {
	//printf("Called render with sx=%d sy=%d x0=%d y0=%d\n", sx, sy, x0, y0);
    if (sx >= 128 || sy >= 128) return;
    // width and height count sprites and may be fractional, a part of a pixel left out; the sheet ends at 128 pixels
    // both ways
    int16_t pw = MIN(fix32_mul(width, fix32_from_int8(8)).i, 128 - sx);
    int16_t ph = MIN(fix32_mul(height, fix32_from_int8(8)).i, 128 - sy);
    int16_t dx = x0 - drawstate.camera_x;
    int16_t dy = y0 - drawstate.camera_y;
    ClipBounds clip = clip_bounds();
    int32_t xmin = MAX(0, clip.x0 - dx), xmax = MIN(pw, clip.x1 - dx);
    int32_t ymin = MAX(0, clip.y0 - dy), ymax = MIN(ph, clip.y1 - dy);
    if (xmin >= xmax || ymin >= ymax) return;

    uint8_t lut[16];
    sprite_colors(lut, paletteIdx);
    const uint8_t* packed = sprite_source_packed(s);
    if (packed != NULL) render_rows(NULL, packed, lut, sx, sy, dx, dy, pw, ph, xmin, xmax, ymin, ymax, flip_x, flip_y);
    else render_rows(s->sprite_data, NULL, lut, sx, sy, dx, dy, pw, ph, xmin, xmax, ymin, ymax, flip_x, flip_y);
}

// The source pixel pico-8's sspr draws at destination pixel i: the step, m source pixels over n, is truncated to 16.16,
// and each pixel samples at its centre, so where (i + 1/2) * m / n is a whole number the truncation puts it one before
static int16_t stretched_source(int32_t i, uint32_t step) {
    return (int16_t)(((uint64_t)(2 * i + 1) * step) >> 17);
}

static inline __attribute__((always_inline)) void stretched_rows(const uint8_t* unpacked, const uint8_t* packed, const uint8_t lut[16],
        int16_t sy, uint32_t step_y, int16_t screen_x0, int16_t screen_y0, int16_t xmin, int16_t xmax,
        int16_t ymin, int16_t ymax, const int16_t* src_xs, bool flip_y, int16_t mirror_y) {
    int16_t count = xmax - xmin;
    // a row's colors are made once for every screen row that samples the same sheet row, as a stretched sprite's do
    uint8_t colors[SCREEN_WIDTH];
    int16_t made_for = -1;
    // fillp's sprite flag is read once here: inside the loop every store to the screen could have changed it
    bool patterned = drawstate.fill_value & FILL_SPRITES;
    for (int16_t y = ymin; y < ymax; y++) {
        int16_t src_y = sy + stretched_source(y, step_y);
        // pixels outside the sheet draw nothing
        if (src_y < 0 || src_y >= 128) continue;
        if (flip_y) src_y = mirror_y - src_y;
        if (src_y != made_for) {
            for (int16_t k = 0; k < count; k++) colors[k] = lut[sheet_pixel(unpacked, packed, src_xs[k], src_y)];
            made_for = src_y;
        }
        if (!patterned) {
            row_write(screen_x0 + xmin, screen_y0 + y, count, colors);
            continue;
        }
        for (int16_t k = 0; k < count; k++) {
            if (colors[k] != SPRITE_TRANSPARENT) plot_secondary(screen_x0 + xmin + k, screen_y0 + y, colors[k]);
        }
    }
}

CACHE_PROOF void render_stretched(Spritesheet* s, int16_t sx, int16_t sy, int16_t sw, int16_t sh, int16_t dx, int16_t dy,
		      int16_t dw, int16_t dh, bool flip_x, bool flip_y) {
    // a negative destination size draws the other way from dx or dy, mirrored
    if (dw < 0) {
        dx += dw;
        dw = -dw;
        flip_x = !flip_x;
    }
    if (dh < 0) {
        dy += dh;
        dh = -dh;
        flip_y = !flip_y;
    }
    if (sw <= 0 || sh <= 0 || dw == 0 || dh == 0) return;
    // pico-8 draws nothing from a source wider or taller than the sheet, even one partly on it
    if (sw > 128 || sh > 128) return;
    if (sx >= 128 || sy >= 128 || sx + sw <= 0 || sy + sh <= 0) return;
    // the position past the camera wraps to 16 bits as pico-8's does; how far it is from the clip can be more
    int16_t screen_x0 = dx - drawstate.camera_x;
    int16_t screen_y0 = dy - drawstate.camera_y;
    ClipBounds clip = clip_bounds();
    int32_t xmin = MAX(0, clip.x0 - screen_x0), xmax = MIN(dw, clip.x1 - screen_x0);
    int32_t ymin = MAX(0, clip.y0 - screen_y0), ymax = MIN(dh, clip.y1 - screen_y0);
    if (xmin >= xmax || ymin >= ymax) return;

    // the clip keeps the columns drawn within the screen's width, so each one's source is worked out once
    uint32_t step_x = ((uint32_t)sw << 16) / dw;
    uint32_t step_y = ((uint32_t)sh << 16) / dh;
    int16_t src_xs[SCREEN_WIDTH];
    for (int16_t x = xmin; x < xmax; x++) src_xs[x - xmin] = sx + stretched_source(x, step_x);
    // columns outside the sheet draw nothing; the sources only go one way along the row, so those are at its ends
    int16_t skip = 0;
    while (xmin + skip < xmax && src_xs[skip] < 0) skip++;
    while (xmax > xmin + skip && src_xs[xmax - 1 - xmin] >= 128) xmax--;
    if (xmin + skip >= xmax) return;
    // a flip mirrors the part of the source on the sheet, which isn't the same as mirroring where it lands once it's
    // stretched, nor the whole source when some is off the sheet
    int16_t mirror_x = MAX(sx, 0) + MIN(sx + sw, 128) - 1;
    int16_t mirror_y = MAX(sy, 0) + MIN(sy + sh, 128) - 1;
    if (flip_x) {
        for (int16_t x = xmin + skip; x < xmax; x++) src_xs[x - xmin] = mirror_x - src_xs[x - xmin];
    }
    const int16_t* sources = &src_xs[skip];
    xmin += skip;
    const uint8_t* lut = draw_colors();
    const uint8_t* packed = sprite_source_packed(s);
    if (packed != NULL) {
        stretched_rows(NULL, packed, lut, sy, step_y, screen_x0, screen_y0, xmin, xmax, ymin, ymax, sources, flip_y, mirror_y);
    } else {
        stretched_rows(s->sprite_data, NULL, lut, sy, step_y, screen_x0, screen_y0, xmin, xmax, ymin, ymax, sources, flip_y,
                       mirror_y);
    }
}

// pico-8 draws nothing for a sprite number outside the sheet's 256, negative ones included
void render_many(Spritesheet* s, int16_t n, int16_t x0, int16_t y0, int paletteIdx, bool flip_x, bool flip_y, fix32_t width, fix32_t height) {
    if (n < 0 || n > 255) return;
    uint8_t sx = (n % 16) * 8, sy = (n / 16) * 8;
    bool one_sprite = fix32_equals(width, __ONE) && fix32_equals(height, __ONE);
    if (one_sprite && !flip_x && !flip_y) _fast_render(s, sx, sy, x0, y0);
    else if (one_sprite) fast_render_flipped(s, sx, sy, x0, y0, flip_x, flip_y);
    else _render(s, sx, sy, x0, y0, paletteIdx, flip_x, flip_y, width, height);
}

void _pset(int16_t x, int16_t y, int16_t idx) {
    drawstate.pen_color = idx;
    int16_t tx = x-drawstate.camera_x;
    int16_t ty = y-drawstate.camera_y;
    if (tx < 0 || tx >= SCREEN_WIDTH || ty < 0 || ty  >= SCREEN_HEIGHT) return;
    shape_pixel(tx, ty, idx);
}

// what sget, mget and pget give outside what they read: 0, or with 0x5f36's bit, what the cart poked at reg
#define SGET_OUT_OF_RANGE 0x5f59
#define MGET_OUT_OF_RANGE 0x5f5a
#define PGET_OUT_OF_RANGE 0x5f5b

static uint8_t out_of_range(uint16_t reg) {
    return feature_on(FEATURE_OUT_OF_RANGE_VALUES) ? ram[reg - 0x4300] : 0;
}

uint8_t _sget(int16_t x, int16_t y) {
    if (x < 0 || x > 127 || y < 0 || y > 127) return out_of_range(SGET_OUT_OF_RANGE);
    return sheet_pixel(graphics.game.sprite_data, sprite_source_packed(&graphics.game), x, y);
}

// sset writes where sget reads
void _sset(int16_t x, int16_t y, uint8_t color) {
    if (x < 0 || x > 127 || y < 0 || y > 127) return;
    uint8_t* window = gfx_window;
    if (window == NULL) {
        graphics.game.sprite_data[y * 128 + x] = color;
        return;
    }
    uint8_t* pair = &window[y * 64 + x / 2];
    *pair = x & 1 ? (*pair & 0x0f) | color << 4 : (*pair & 0xf0) | color;
}
