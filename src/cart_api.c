#include <time.h>
#include "console_api.h"

// The pico-8 console API, called by compiled carts with the lbw builtin calling convention: arguments are
// borrowed, results are written with rt_return. Part of the engine's translation unit, so it works directly
// on engine state. Functions pico-8 defines with several results (camera, clip, ...) return only the first.

static void ret_none(rt_value* out, uint8_t nout) {
    rt_return(out, nout, NULL, 0);
}

static void ret_value(rt_value* out, uint8_t nout, rt_value v) {
    rt_return(out, nout, &v, 1);
}

static void ret_int(rt_value* out, uint8_t nout, int32_t v) {
    ret_value(out, nout, RT_INT(v));
}

// a number argument passed by value, read as rt_arg_int and rt_arg_opt_int read them from an array
static inline int16_t value_int(rt_value v) {
    return v.tag == RT_NUM ? v.num.i : rt_int_value(v);
}

// ---- pico-8 memory ----
CACHE_PROOF uint8_t rt_peek(uint16_t addr) {
    return mem_read(addr);
}

// peek, peek2 and peek4: the value of `width` bytes at an address, little-endian; given a count, that many
// values from consecutive addresses (pico-8 0.2), as carts read back a save in one call
static void peek_values(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs, uint8_t width) {
    uint16_t addr = (uint16_t)rt_arg_int(args, nargs, 0);
    int16_t n = rt_arg_int_or(args, nargs, 1, 1);
    // only the values the caller takes are read
    uint16_t count = n <= 0 ? 0 : nout == RT_MULTRET ? (uint16_t)n : MIN((uint16_t)n, nout);
    rt_value inline_values[8];
    rt_value* values = count <= 8 ? inline_values : malloc(count * sizeof(rt_value));
    assert(values != NULL);
    for (uint16_t i = 0; i < count; i++) {
        uint32_t v = 0;
        for (uint8_t b = 0; b < width; b++) v |= (uint32_t)mem_read(addr + i * width + b) << (8 * b);
        values[i] = width == 4 ? RT_NUM_BITS(v) : width == 2 ? RT_INT((int16_t)v) : RT_INT(v);
    }
    rt_return(out, nout, values, count);
    if (values != inline_values) free(values);
}

void p8_peek(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    peek_values(out, nout, args, nargs, 1);
}

void p8_peek2(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    peek_values(out, nout, args, nargs, 2);
}

void p8_peek4(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    peek_values(out, nout, args, nargs, 4);
}

static inline uint32_t poke_arg(const rt_value* args, uint16_t nargs, uint16_t i, uint8_t width) {
    return width == 4 ? (uint32_t)rt_arg_num(args, nargs, i, __ZERO).bits : (uint32_t)rt_arg_int(args, nargs, i);
}

// poke, poke2 and poke4: each value `width` bytes, little-endian, from the address on, the values of a call written as
// one block. They write a value even when the call passes none, which reads 0 as nil does.
static void poke_args(const rt_value* args, uint16_t nargs, uint8_t width) {
    uint16_t a = (uint16_t)rt_arg_int(args, nargs, 0);
    if (nargs <= 2) {
        mem_write_value(a, poke_arg(args, nargs, 1, width), width);
        return;
    }
    uint8_t bytes[256];
    for (uint16_t arg = 1; arg < nargs;) {
        uint16_t n = 0;
        for (; arg < nargs && n < sizeof(bytes); arg++, n += width) {
            uint32_t value = poke_arg(args, nargs, arg, width);
            for (uint8_t b = 0; b < width; b++) bytes[n + b] = value >> (8 * b);
        }
        mem_write_block(a, bytes, n, memory_windows_now(), WINDOWS_AS_WRITTEN);
        a = (uint16_t)(a + n);
    }
}

void p8_poke(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // a byte at a time is how carts unpack their data, many thousands of calls
    if (nargs <= 2) mem_write((uint16_t)rt_arg_int(args, nargs, 0), (uint8_t)rt_arg_int(args, nargs, 1));
    else poke_args(args, nargs, 1);
    ret_none(out, nout);
}

void p8_poke_raw(int32_t addr, int32_t value) {
    mem_write((uint16_t)(addr >> 16), (uint8_t)(value >> 16));
}

void p8_poke2(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    poke_args(args, nargs, 2);
    ret_none(out, nout);
}

void p8_poke4(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    poke_args(args, nargs, 4);
    ret_none(out, nout);
}

void p8_poke4_words(int32_t addr, const int32_t* words, uint16_t count) {
    uint16_t a = (uint16_t)(addr >> 16);
    if (count == 1) {
        mem_write_value(a, (uint32_t)words[0], 4);
        return;
    }
    uint8_t bytes[256];
    for (uint16_t done = 0; done < count;) {
        uint16_t n = MIN(count - done, sizeof(bytes) / 4);
        for (uint16_t i = 0; i < n; i++) {
            for (uint8_t b = 0; b < 4; b++) bytes[i * 4 + b] = (uint32_t)words[done + i] >> (8 * b);
        }
        mem_write_block(a, bytes, n * 4, memory_windows_now(), WINDOWS_AS_WRITTEN);
        a = (uint16_t)(a + n * 4);
        done += n;
    }
}

// the whole part of a number a direct entry takes as fix32 bits, as rt_arg_int reads a number argument
static inline int16_t whole(int32_t bits) {
    return ((fix32_t){.bits = bits}).i;
}

void p8_poke4_values(rt_value addr, rt_value value) {
    mem_write_value((uint16_t)value_int(addr), (uint32_t)rt_num_value(value, __ZERO).bits, 4);
}

static void memcpy_at(int16_t dst, int16_t src, int16_t len) {
    // overlapping ranges copy like memmove
    if (len > 0) mem_move((uint16_t)dst, (uint16_t)src, len);
}

void p8_memcpy(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    memcpy_at(rt_arg_int(args, nargs, 0), rt_arg_int(args, nargs, 1), rt_arg_int(args, nargs, 2));
    ret_none(out, nout);
}

void p8_memcpy_raw(int32_t dst, int32_t src, int32_t len) {
    memcpy_at(whole(dst), whole(src), whole(len));
}

static void memset_at(int16_t dst, int16_t value, int16_t len) {
    if (len > 0) mem_fill((uint16_t)dst, (uint8_t)value, len);
}

void p8_memset(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    memset_at(rt_arg_int(args, nargs, 0), rt_arg_int(args, nargs, 1), rt_arg_int(args, nargs, 2));
    ret_none(out, nout);
}

void p8_memset_raw(int32_t dst, int32_t value, int32_t len) {
    memset_at(whole(dst), whole(value), whole(len));
}

// reload(dest, source, length, [file]): copies a cart's data into memory, the running cart's unless a string
// names another, as pico-8 reads its own for any other file; a call that doesn't pass the length reloads all of it,
// whatever else it passes, as pico-8 does. It gives the length, or 0 for a file that isn't there.
void p8_reload(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    bool partial = nargs >= 3;
    uint16_t dst = partial ? (uint16_t)rt_arg_int(args, nargs, 0) : 0;
    uint16_t src = partial ? (uint16_t)rt_arg_int(args, nargs, 1) : 0;
    int16_t len = partial ? rt_arg_int(args, nargs, 2) : 0x4300;
    const GameCart* cart = loaded_cart;
    if (nargs > 3 && rt_is_str(args[3])) {
        cart = cart_by_name(rt_str_data(args[3]), rt_str_len(args[3]));
        // carts probe for the files they might have, telling them by the 0
        if (cart == NULL) {
            ret_int(out, nout, 0);
            return;
        }
    }
    ret_int(out, nout, len);
    if (len <= 0) return;
    if (src + len > 0x4300) rt_error("reload: 0x%x+0x%x reaches past the cart's data into its code", src, len);
    rom_copy(cart, dst, src, len);
}

// The carts are read-only flash images, so cstore writes nothing, as pico-8 does for carts it can't write
// (ones on the BBS). Carts that care read back what they stored.
void p8_cstore(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_none(out, nout);
}

// load(file, [breadcrumb], [param]): ends this cart and starts the named one; false when there's no such cart, as
// for a file that is no string
void p8_load(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    const GameCart* cart = nargs > 0 && rt_is_str(args[0]) ? cart_by_name(rt_str_data(args[0]), rt_str_len(args[0]))
                                                           : NULL;
    if (cart == NULL) {
        ret_value(out, nout, RT_FALSE_V);
        return;
    }
    rt_value breadcrumb = nargs > 1 ? args[1] : RT_NIL_V;
    rt_value param = RT_NIL_V;
    // carts pass a number as the parameter too, which the next one reads back as its text with stat(6)
    if (nargs > 2 && (rt_is_str(args[2]) || args[2].tag == RT_NUM)) rt_tostring(&param, args[2]);
    else if (nargs > 2 && args[2].tag != RT_NIL) rt_error("load: the parameter must be a string or a number");
    if (!rt_is_str(breadcrumb) && breadcrumb.tag != RT_NIL) rt_error("load: the breadcrumb must be a string");
    handoff_load(cart,
                 rt_is_str(param) ? rt_str_data(param) : NULL, rt_is_str(param) ? rt_str_len(param) : 0,
                 rt_is_str(breadcrumb) ? rt_str_data(breadcrumb) : NULL,
                 rt_is_str(breadcrumb) ? rt_str_len(breadcrumb) : 0);
}

// the bundled carts, by the file names load() and reload() take
void p8_ls(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    rt_value files = rt_table_new(cart_count(), 0);
    for (uint16_t i = 0; i < cart_count(); i++) {
        const char* filename = cart_at(i)->filename;
        rt_value name = rt_str_new((const uint8_t*)filename, strlen(filename));
        rt_rawset(files, RT_INT(i + 1), name);
        rt_release(&name);
    }
    ret_value(out, nout, files);
    rt_release(&files);
}

// ---- drawing ----

static void clip_reset(void) {
    clip_set(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
}

void p8_cls(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    gfx_cls(rt_arg_opt_int(args, nargs, 0, 0));
    clip_reset();
    drawstate.cursor_x = 0;
    drawstate.cursor_y = 0;
    ram[PRINT_MARGIN - 0x4300] = 0;
    ret_none(out, nout);
}

// spr draws one sprite unless the call passes a width, and then reads its height too, which it doesn't pass reading 0
// as nil does
static bool spr_sized(uint16_t nargs) {
    return nargs > 3;
}

void p8_spr_raw(int32_t n, int32_t x, int32_t y, int32_t w, int32_t h, uint16_t nargs) {
    fix32_t width = spr_sized(nargs) ? (fix32_t){.bits=w} : __ONE;
    fix32_t height = spr_sized(nargs) ? (fix32_t){.bits=h} : __ONE;
    render_many(&graphics.game, ((fix32_t){.bits=n}).i, ((fix32_t){.bits=x}).i,
                ((fix32_t){.bits=y}).i, -1, false, false, width, height);
}

void p8_spr_args(const rt_value* args, uint16_t nargs) {
    int16_t n = rt_arg_int(args, nargs, 0);
    int16_t x = rt_arg_opt_int(args, nargs, 1, 0);
    int16_t y = rt_arg_opt_int(args, nargs, 2, 0);
    fix32_t w = spr_sized(nargs) ? rt_arg_num(args, nargs, 3, __ZERO) : __ONE;
    fix32_t h = spr_sized(nargs) ? rt_arg_num(args, nargs, 4, __ZERO) : __ONE;
    bool flip_x = rt_arg_opt_bool(args, nargs, 5, false);
    bool flip_y = rt_arg_opt_bool(args, nargs, 6, false);
    render_many(&graphics.game, n, x, y, -1, flip_x, flip_y, w, h);
}

// spr given values the compiler couldn't prove numbers, or flips, one by one rather than in an array built for it,
// with how many the call passes; a missing argument comes as nil, and they're read in the generic entry's order
void p8_spr_values(rt_value n, rt_value x, rt_value y, rt_value w, rt_value h, rt_value flip_x, rt_value flip_y,
                   uint16_t nargs) {
    int16_t sprite = value_int(n);
    int16_t at_x = value_int(x);
    int16_t at_y = value_int(y);
    fix32_t width = spr_sized(nargs) ? rt_num_value(w, __ZERO) : __ONE;
    fix32_t height = spr_sized(nargs) ? rt_num_value(h, __ZERO) : __ONE;
    render_many(&graphics.game, sprite, at_x, at_y, -1, rt_truthy(flip_x), rt_truthy(flip_y), width, height);
}

void p8_spr(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    p8_spr_args(args, nargs);
    ret_none(out, nout);
}

// sspr draws at the size it takes unless the call passes a width, and then reads its height too, which it doesn't
// pass reading 0 as nil does
static bool sspr_sized(uint16_t nargs) {
    return nargs > 6;
}

void p8_sspr_values(rt_value sx, rt_value sy, rt_value sw, rt_value sh, rt_value dx, rt_value dy, rt_value dw,
                    rt_value dh, rt_value flip_x, rt_value flip_y, uint16_t nargs) {
    int16_t from_x = value_int(sx);
    int16_t from_y = value_int(sy);
    int16_t from_w = value_int(sw);
    int16_t from_h = value_int(sh);
    int16_t to_x = value_int(dx);
    int16_t to_y = value_int(dy);
    int16_t to_w = sspr_sized(nargs) ? value_int(dw) : from_w;
    int16_t to_h = sspr_sized(nargs) ? value_int(dh) : from_h;
    render_stretched(&graphics.game, from_x, from_y, from_w, from_h, to_x, to_y, to_w, to_h, rt_truthy(flip_x),
                     rt_truthy(flip_y));
}

void p8_sspr_raw(int32_t sx, int32_t sy, int32_t sw, int32_t sh, int32_t dx, int32_t dy, int32_t dw, int32_t dh,
                 uint16_t nargs) {
    int16_t from_w = whole(sw), from_h = whole(sh);
    render_stretched(&graphics.game, whole(sx), whole(sy), from_w, from_h, whole(dx), whole(dy),
                     sspr_sized(nargs) ? whole(dw) : from_w, sspr_sized(nargs) ? whole(dh) : from_h, false, false);
}

void p8_sspr(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    int16_t sx = rt_arg_int(args, nargs, 0);
    int16_t sy = rt_arg_int(args, nargs, 1);
    int16_t sw = rt_arg_int(args, nargs, 2);
    int16_t sh = rt_arg_int(args, nargs, 3);
    int16_t dx = rt_arg_int(args, nargs, 4);
    int16_t dy = rt_arg_int(args, nargs, 5);
    int16_t dw = sspr_sized(nargs) ? rt_arg_int(args, nargs, 6) : sw;
    int16_t dh = sspr_sized(nargs) ? rt_arg_int(args, nargs, 7) : sh;
    bool flip_x = rt_arg_opt_bool(args, nargs, 8, false);
    bool flip_y = rt_arg_opt_bool(args, nargs, 9, false);
    render_stretched(&graphics.game, sx, sy, sw, sh, dx, dy, dw, dh, flip_x, flip_y);
    ret_none(out, nout);
}

void p8_map(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    int16_t map_x = rt_arg_opt_int(args, nargs, 0, 0);
    int16_t map_y = rt_arg_opt_int(args, nargs, 1, 0);
    int16_t screen_x = rt_arg_opt_int(args, nargs, 2, 0);
    int16_t screen_y = rt_arg_opt_int(args, nargs, 3, 0);
    // without a size, the whole map, its bottom half (shared with the sprite sheet) included
    int16_t cells_w = rt_arg_opt_int(args, nargs, 4, 128);
    int16_t cells_h = rt_arg_opt_int(args, nargs, 5, 64);
    MapLayer layer = map_layer(rt_arg_opt_int(args, nargs, 6, 0));
    map(map_x, map_y, screen_x, screen_y, cells_w, cells_h, layer);
    ret_none(out, nout);
}

void p8_map_raw(int32_t map_x, int32_t map_y, int32_t screen_x, int32_t screen_y, int32_t cells_w, int32_t cells_h,
                int32_t layer) {
    map(whole(map_x), whole(map_y), whole(screen_x), whole(screen_y), whole(cells_w), whole(cells_h),
        map_layer(whole(layer)));
}

// a map coordinate of tline's at the precision a cart set, at the one that makes 1 a map cell, which tline() draws
// with
static fix32_t tline_coordinate(fix32_t at) {
    int16_t shift = drawstate.tline_precision - TLINE_CELL_PRECISION;
    if (shift >= 32 || shift <= -32) return __ZERO;
    return (fix32_t){.bits = shift >= 0 ? at.bits >> shift : (int32_t)((uint32_t)at.bits << -shift)};
}

void p8_tline(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // tline(bits) sets the precision, 0 the default, and gives the one it replaces, as tline() gives the precision
    if (nargs < 2) {
        int16_t previous = drawstate.tline_precision;
        if (nargs == 1) {
            int16_t bits = rt_arg_int(args, nargs, 0);
            drawstate.tline_precision = bits == 0 ? TLINE_CELL_PRECISION : bits;
        }
        ret_int(out, nout, previous);
        return;
    }
    int16_t x0 = rt_arg_opt_int(args, nargs, 0, 0);
    int16_t y0 = rt_arg_opt_int(args, nargs, 1, 0);
    int16_t x1 = rt_arg_opt_int(args, nargs, 2, 0);
    int16_t y1 = rt_arg_opt_int(args, nargs, 3, 0);
    fix32_t mx = rt_arg_num(args, nargs, 4, __ZERO);
    fix32_t my = rt_arg_num(args, nargs, 5, __ZERO);
    // one map pixel per screen pixel, along x
    fix32_t mdx = rt_arg_num_or(args, nargs, 6, (fix32_t){.bits = 0x2000});
    fix32_t mdy = rt_arg_num(args, nargs, 7, __ZERO);
    MapLayer layer = map_layer(rt_arg_opt_int(args, nargs, 8, 0));
    tline(x0, y0, x1, y1, tline_coordinate(mx), tline_coordinate(my), tline_coordinate(mdx), tline_coordinate(mdy),
          layer);
    ret_none(out, nout);
}

CACHE_PROOF void p8_tline_raw(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t mx, int32_t my, int32_t mdx, int32_t mdy,
                  int32_t layer) {
    tline(whole(x0), whole(y0), whole(x1), whole(y1), tline_coordinate((fix32_t){.bits = mx}),
          tline_coordinate((fix32_t){.bits = my}), tline_coordinate((fix32_t){.bits = mdx}),
          tline_coordinate((fix32_t){.bits = mdy}), map_layer(whole(layer)));
}

static int16_t mget_at(int16_t x, int16_t y) {
    // negative coordinates are past the map's width and height as unsigned ones, which are at most 256
    if ((uint16_t)x >= map_layout.width || (uint16_t)y >= map_layout.height) return out_of_range(MGET_OUT_OF_RANGE);
    return map_cell(x, y);
}

void p8_mget(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_int(out, nout, mget_at(rt_arg_opt_int(args, nargs, 0, 0), rt_arg_opt_int(args, nargs, 1, 0)));
}

CACHE_PROOF int32_t p8_mget_raw(int32_t x, int32_t y) {
    return RT_INT(mget_at(whole(x), whole(y))).num.bits;
}

static void mset_at(int16_t x, int16_t y, uint8_t n) {
    if ((uint16_t)x < map_layout.width && (uint16_t)y < map_layout.height) {
        map_cell_set(x, y, n);
    }
}

void p8_mset(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    mset_at(rt_arg_opt_int(args, nargs, 0, 0), rt_arg_opt_int(args, nargs, 1, 0), rt_arg_opt_int(args, nargs, 2, 0));
    ret_none(out, nout);
}

void p8_mset_raw(int32_t x, int32_t y, int32_t n) {
    mset_at(whole(x), whole(y), whole(n));
}

// pico-8 keeps flags for the sheet's 256 sprites, in bits 0-7: any other sprite number or bit reads none and sets
// nothing
static bool flag_sprite(int16_t n) {
    return n >= 0 && n <= 255;
}

static bool flag_bit(int16_t bit) {
    return bit >= 0 && bit <= 7;
}

static uint8_t sprite_flags(int16_t n) {
    return flag_sprite(n) ? graphics.game.flags[n] : 0;
}

static bool sprite_flag(int16_t n, int16_t bit) {
    return flag_bit(bit) && (sprite_flags(n) >> bit & 1);
}

void p8_fget(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // fget() gives nothing, where fget(nil) is sprite 0's flags
    if (nargs == 0) {
        ret_none(out, nout);
        return;
    }
    int16_t n = rt_arg_int(args, nargs, 0);
    if (nargs < 2) {
        ret_int(out, nout, sprite_flags(n));
        return;
    }
    ret_value(out, nout, RT_BOOL_V(sprite_flag(n, rt_arg_int(args, nargs, 1))));
}

int32_t p8_fget_flags(int32_t n) {
    return RT_INT(sprite_flags(whole(n))).num.bits;
}

bool p8_fget_flag(int32_t n, int32_t bit) {
    return sprite_flag(whole(n), whole(bit));
}

void p8_fset(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // fset(n) sets nothing, where fset(n, nil) clears every flag
    if (nargs < 2) {
        ret_none(out, nout);
        return;
    }
    int16_t n = rt_arg_int(args, nargs, 0);
    if (nargs < 3) {
        uint8_t flags = rt_arg_int(args, nargs, 1);
        if (flag_sprite(n)) graphics.game.flags[n] = flags;
        ret_none(out, nout);
        return;
    }
    int16_t bit = rt_arg_int(args, nargs, 1);
    bool set = rt_arg_opt_bool(args, nargs, 2, false);
    if (!flag_sprite(n) || !flag_bit(bit)) {
        ret_none(out, nout);
        return;
    }
    if (set) graphics.game.flags[n] |= 1 << bit;
    else graphics.game.flags[n] &= ~(1 << bit);
    ret_none(out, nout);
}

// A color argument as the call gives it: none, or the number it passes, which nil and anything else that isn't one
// read as rt_num_value reads them. The generic entries take it from their arguments, the direct ones from its fix32
// bits and how many arguments the call passes.
typedef struct {
    bool given;
    fix32_t value;
} ColorArg;

static ColorArg color_at(const rt_value* args, uint16_t nargs, uint8_t i) {
    return i < nargs ? (ColorArg){true, rt_num_value(args[i], __ZERO)} : (ColorArg){false, __ZERO};
}

static ColorArg color_bits(int32_t bits, uint16_t nargs, uint8_t i) {
    return (ColorArg){i < nargs, {.bits = bits}};
}

// a pico-8 color argument: the low nibble is the color, the high one the fill pattern's second color, which
// needs fillp(); without it only the color is kept, as everything that draws indexes 16-entry tables with it
static uint8_t color_of(ColorArg arg, uint8_t fallback) {
    return (arg.given ? arg.value.i : fallback) & 0x0f;
}

static uint8_t color_arg(const rt_value* args, uint16_t nargs, uint8_t i, uint8_t fallback) {
    return color_of(color_at(args, nargs, i), fallback);
}

#define FILL_FLAGS_REGISTER 0x5f34

// what a shape's color argument asks for: the color, and whether a filled shape covers everything but itself
typedef struct {
    uint8_t color;
    bool inverted;
} Pen;

// A shape's color argument: the low nibble is the color, the next the secondary color fill patterns use. With
// 0x5f34 bit 0x1, an argument with 0x1000.0000 set also sets the fill pattern, which stays like fillp's: the
// pattern in its fraction and the transparency, sprite and global palette flags in 0x0700.0000. With bit 0x2,
// 0x1800.0000 inverts circfill, ovalfill, rectfill and rrectfill.
static CACHE_PROOF Pen pen_of(ColorArg arg) {
    uint8_t flags = ram[FILL_FLAGS_REGISTER - 0x4300];
    // with no color given, both of 0x5f25's colors stay, the secondary as well as the pen
    int16_t current = drawstate.pen_color | drawstate.fill_secondary << 4;
    // without the flags only the integer part matters, and every shape call reads one
    if (!(flags & 0x3)) {
        int16_t raw = arg.given ? arg.value.i : current;
        drawstate.fill_secondary = (raw >> 4) & 0x0f;
        drawstate.pen_color = raw & 0x0f;
        return (Pen){drawstate.pen_color, false};
    }
    uint32_t bits = (uint32_t)(arg.given ? arg.value : (fix32_t){.bits = current << 16}).bits;
    if ((flags & 0x1) && (bits & 0x10000000)) {
        uint16_t pattern = bits & 0xffff;
        uint16_t fraction = (bits >> 24 & 1) << 15 | (bits >> 25 & 1) << 14 | (bits >> 26 & 1) << 13;
        drawstate.fill_pattern = pattern;
        drawstate.fill_value = (int32_t)((uint32_t)pattern << 16 | fraction);
        drawstate.fill_transparent = (fraction & 0x8000) != 0;
    }
    drawstate.fill_secondary = (bits >> 20) & 0x0f;
    drawstate.pen_color = (bits >> 16) & 0x0f;
    return (Pen){drawstate.pen_color, (flags & 0x2) && (bits & 0x18000000) == 0x18000000};
}

static Pen pen_arg(const rt_value* args, uint16_t nargs, uint8_t i) {
    return pen_of(color_at(args, nargs, i));
}

static uint8_t pen(const rt_value* args, uint16_t nargs, uint8_t i) {
    return pen_arg(args, nargs, i).color;
}

// 0x5f35 bit 0: the previous line's end isn't one to continue from; line() sets it, and the next line(x1, y1)
// only starts there
#define LINE_END_UNSET_REGISTER 0x5f35

// line's arguments by position, each read as rt_num_value reads it, of which the call passes nargs: what each is
// depends on how many it passes
static void line_draw(const fix32_t* given, uint16_t nargs) {
    // line() and line(col) leave no end to continue from, line(col) setting the color
    if (nargs < 2) {
        if (nargs == 1) pen_of((ColorArg){true, given[0]});
        ram[LINE_END_UNSET_REGISTER - 0x4300] = 1;
        return;
    }
    bool unset = ram[LINE_END_UNSET_REGISTER - 0x4300] & 1;
    ram[LINE_END_UNSET_REGISTER - 0x4300] = 0;
    int16_t x0, y0, x1, y1;
    if (nargs <= 3 && unset) {
        drawstate.line_x = given[0].i;
        drawstate.line_y = given[1].i;
        pen_of((ColorArg){nargs > 2, given[2]});
        return;
    }
    if (nargs <= 3) {
        // line(x1, y1, [col]) continues from the end of the previous line
        x0 = drawstate.line_x;
        y0 = drawstate.line_y;
        x1 = given[0].i;
        y1 = given[1].i;
        pen_of((ColorArg){nargs > 2, given[2]});
    } else {
        x0 = given[0].i;
        y0 = given[1].i;
        x1 = given[2].i;
        y1 = given[3].i;
        pen_of((ColorArg){nargs > 4, given[4]});
    }
    drawstate.line_x = x1;
    drawstate.line_y = y1;
    gfx_line(x0-drawstate.camera_x, y0-drawstate.camera_y, x1-drawstate.camera_x, y1-drawstate.camera_y, drawstate.pen_color);
}

void p8_line(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    fix32_t given[5];
    for (uint16_t i = 0; i < 5; i++) given[i] = rt_num_value(rt_arg(args, nargs, i), __ZERO);
    line_draw(given, nargs);
    ret_none(out, nout);
}

void p8_line_raw(int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, uint16_t nargs) {
    const fix32_t given[5] = {{.bits = a}, {.bits = b}, {.bits = c}, {.bits = d}, {.bits = e}};
    line_draw(given, nargs);
}

// what rect, rectfill, oval and ovalfill draw between two corners
typedef enum { SHAPE_RECT, SHAPE_RECTFILL, SHAPE_OVAL, SHAPE_OVALFILL } CornerShape;

static void corner_shape(CornerShape shape, int16_t x0, int16_t y0, int16_t x1, int16_t y1, ColorArg color) {
    Pen p = pen_of(color);
    x0 -= drawstate.camera_x;
    y0 -= drawstate.camera_y;
    x1 -= drawstate.camera_x;
    y1 -= drawstate.camera_y;
    switch (shape) {
    case SHAPE_RECT:
        gfx_rect(x0, y0, x1, y1, p.color);
        return;
    case SHAPE_OVAL:
        gfx_oval(x0, y0, x1, y1, p.color);
        return;
    case SHAPE_RECTFILL:
    case SHAPE_OVALFILL:
        break;
    }
    if (p.inverted) inverted_begin();
    if (shape == SHAPE_RECTFILL) gfx_rectfill(x0, y0, x1, y1, p.color);
    else gfx_ovalfill(x0, y0, x1, y1, p.color);
    if (p.inverted) inverted_end(p.color);
}

static CACHE_PROOF void corner_shape_args(CornerShape shape, const rt_value* args, uint16_t nargs) {
    corner_shape(shape, rt_arg_opt_int(args, nargs, 0, 0), rt_arg_opt_int(args, nargs, 1, 0),
                 rt_arg_opt_int(args, nargs, 2, 0), rt_arg_opt_int(args, nargs, 3, 0), color_at(args, nargs, 4));
}

static void corner_shape_raw(CornerShape shape, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t color,
                             uint16_t nargs) {
    corner_shape(shape, whole(x0), whole(y0), whole(x1), whole(y1), color_bits(color, nargs, 4));
}

void p8_rect(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    corner_shape_args(SHAPE_RECT, args, nargs);
    ret_none(out, nout);
}

void p8_rect_raw(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t color, uint16_t nargs) {
    corner_shape_raw(SHAPE_RECT, x0, y0, x1, y1, color, nargs);
}

void p8_rectfill(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    corner_shape_args(SHAPE_RECTFILL, args, nargs);
    ret_none(out, nout);
}

CACHE_PROOF void p8_rectfill_raw(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t color, uint16_t nargs) {
    corner_shape_raw(SHAPE_RECTFILL, x0, y0, x1, y1, color, nargs);
}

static void rounded_rect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, ColorArg color, bool fill) {
    Pen p = pen_of(color);
    bool inverted = fill && p.inverted;
    if (inverted) inverted_begin();
    gfx_rrect(x - drawstate.camera_x, y - drawstate.camera_y, w, h, r, p.color, fill);
    if (inverted) inverted_end(p.color);
}

static void rounded_rect_args(const rt_value* args, uint16_t nargs, bool fill) {
    rounded_rect(rt_arg_opt_int(args, nargs, 0, 0), rt_arg_opt_int(args, nargs, 1, 0), rt_arg_opt_int(args, nargs, 2, 0),
                 rt_arg_opt_int(args, nargs, 3, 0), rt_arg_opt_int(args, nargs, 4, 0), color_at(args, nargs, 5), fill);
}

void p8_run(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    cart_end(CART_RESTART);
}

void p8_rrect(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    rounded_rect_args(args, nargs, false);
    ret_none(out, nout);
}

void p8_rrect_raw(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t color, uint16_t nargs) {
    rounded_rect(whole(x), whole(y), whole(w), whole(h), whole(r), color_bits(color, nargs, 5), false);
}

void p8_rrectfill(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    rounded_rect_args(args, nargs, true);
    ret_none(out, nout);
}

void p8_rrectfill_raw(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t color, uint16_t nargs) {
    rounded_rect(whole(x), whole(y), whole(w), whole(h), whole(r), color_bits(color, nargs, 5), true);
}

// a circle's radius: its whole part, and with 0x5f36's even circles, the pixel a fraction of .5 or more adds to the
// circle's width and height
typedef struct {
    int16_t whole;
    int16_t widen;
} CircleRadius;

static CircleRadius circle_radius(fix32_t r) {
    return (CircleRadius){.whole = r.i, .widen = feature_on(FEATURE_EVEN_CIRCLES) && (r.f & 0x8000) ? 1 : 0};
}

// a circle needs the call to pass where it is, nil as it may be
static bool circle_placed(uint16_t nargs) {
    return nargs >= 2;
}

static void circle(int16_t x, int16_t y, fix32_t radius, ColorArg color, bool fill) {
    CircleRadius r = circle_radius(radius);
    Pen p = pen_of(color);
    if (!fill) {
        gfx_circle(x-drawstate.camera_x, y-drawstate.camera_y, r.whole, r.widen, p.color);
        return;
    }
    // a negative radius draws nothing, inverted or not
    if (r.whole < 0) return;
    if (p.inverted) inverted_begin();
    gfx_circlefill(x-drawstate.camera_x, y-drawstate.camera_y, r.whole, r.widen, p.color);
    if (p.inverted) inverted_end(p.color);
}

static void circle_args(const rt_value* args, uint16_t nargs, bool fill) {
    if (!circle_placed(nargs)) return;
    circle(rt_arg_opt_int(args, nargs, 0, 0), rt_arg_opt_int(args, nargs, 1, 0),
           rt_arg_num_or(args, nargs, 2, fix32_from_int16(4)), color_at(args, nargs, 3), fill);
}

void p8_circ(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    circle_args(args, nargs, false);
    ret_none(out, nout);
}

// the call passes at least where the circle is, and the radius is 4 where it doesn't pass one
void p8_circ_raw(int32_t x, int32_t y, int32_t r, int32_t color, uint16_t nargs) {
    circle(whole(x), whole(y), (fix32_t){.bits = r}, color_bits(color, nargs, 3), false);
}

void p8_circfill(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    circle_args(args, nargs, true);
    ret_none(out, nout);
}

void p8_circfill_raw(int32_t x, int32_t y, int32_t r, int32_t color, uint16_t nargs) {
    circle(whole(x), whole(y), (fix32_t){.bits = r}, color_bits(color, nargs, 3), true);
}

void p8_oval(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    corner_shape_args(SHAPE_OVAL, args, nargs);
    ret_none(out, nout);
}

void p8_oval_raw(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t color, uint16_t nargs) {
    corner_shape_raw(SHAPE_OVAL, x0, y0, x1, y1, color, nargs);
}

void p8_ovalfill(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    corner_shape_args(SHAPE_OVALFILL, args, nargs);
    ret_none(out, nout);
}

void p8_ovalfill_raw(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t color, uint16_t nargs) {
    corner_shape_raw(SHAPE_OVALFILL, x0, y0, x1, y1, color, nargs);
}

// what print shows of a value, as tostr gives it: pico-8 prints any value, numbers, booleans and nil included
static rt_value print_text(rt_value v) {
    if (rt_is_str(v)) {
        rt_incref(v);
        return v;
    }
    char text[32];
    rt_tostr_text(v, text);
    return rt_str_new((const uint8_t*)text, strlen(text));
}

// Without coordinates print goes at the cursor, through the camera, and its \n goes back to the left margin.
int32_t p8_print_cursor(const rt_value* args, uint16_t nargs) {
    rt_value text = print_text(rt_arg(args, nargs, 0));
    uint8_t color = color_arg(args, nargs, 1, drawstate.pen_color);
    int16_t cx = drawstate.camera_x, cy = drawstate.camera_y;
    PrintEnd end = print_cart((const char*)rt_str_data(text), rt_str_len(text), drawstate.cursor_x - cx,
                              drawstate.cursor_y - cy, ram[PRINT_MARGIN - 0x4300] - cx, color, PRINT_AT_CURSOR);
    drawstate.cursor_x = end.x + cx;
    drawstate.cursor_y = end.y + cy;
    rt_release(&text);
    return RT_INT(end.right + cx).num.bits;
}

int32_t p8_print_at(const rt_value* args, uint16_t nargs) {
    rt_value text = print_text(rt_arg(args, nargs, 0));
    int16_t x = rt_arg_opt_int(args, nargs, 1, 0);
    int16_t y = rt_arg_opt_int(args, nargs, 2, 0);
    uint8_t color = color_arg(args, nargs, 3, drawstate.pen_color);
    int16_t cx = drawstate.camera_x, cy = drawstate.camera_y;
    PrintEnd end = print_cart((const char*)rt_str_data(text), rt_str_len(text), x - cx, y - cy, x - cx, color,
                              PRINT_PLACED);
    // printing somewhere also moves the cursor and its left margin there
    drawstate.cursor_x = end.x + cx;
    drawstate.cursor_y = end.y + cy;
    ram[PRINT_MARGIN - 0x4300] = x;
    rt_release(&text);
    return RT_INT(end.right + cx).num.bits;
}

// gives where the text ended: its right edge, and the line below it, where the cursor now is
void p8_print(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // print() prints and gives nothing, where print(nil) prints nil's text
    if (nargs == 0) {
        ret_none(out, nout);
        return;
    }
    int32_t right = nargs < 3 ? p8_print_cursor(args, nargs) : p8_print_at(args, nargs);
    rt_value results[2] = {RT_NUM_BITS(right), RT_INT(drawstate.cursor_y)};
    rt_return(out, nout, results, 2);
}

void p8_cursor(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // what it was, as pico-8 gives it
    rt_value previous[3] = {RT_INT(drawstate.cursor_x), RT_INT(drawstate.cursor_y), RT_INT(drawstate.pen_color)};
    drawstate.cursor_x = rt_arg_opt_int(args, nargs, 0, 0);
    ram[PRINT_MARGIN - 0x4300] = drawstate.cursor_x;
    drawstate.cursor_y = rt_arg_opt_int(args, nargs, 1, 0);
    drawstate.pen_color = color_arg(args, nargs, 2, drawstate.pen_color);
    rt_return(out, nout, previous, 3);
}

CACHE_PROOF void p8_color(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    uint8_t old_color = drawstate.pen_color;
    // like a shape's color, it can carry a fill pattern; color() alone is 6
    rt_value color = nargs > 0 ? args[0] : RT_INT(6);
    pen_arg(&color, 1, 0);
    ret_int(out, nout, old_color);
}

// pal's modes: 0 remaps what drawing writes, 1 what the screen shows for a color, where 128-143 are the
// secret colors, 2 the pair of colors a fill pattern applied to sprites draws a color with. Gives what the color
// was mapped to, as pico-8's pal(c0, c1) does.
static uint8_t remap_color(int16_t color, int16_t to, uint8_t mode) {
    uint8_t previous;
    if (mode == 0) {
        // pico-8 gives the whole entry back, and keeps only palt's bit of what made it transparent
        previous = pal_map[color & 0xF] | drawstate.transparency[color & 0xF];
        pal_map[color & 0xF] = to & 0xF;
        drawstate.transparency[color & 0xF] &= PALT_BIT;
        draw_colors_changes++;
        return previous;
    }
    if (mode == 1) {
        previous = screen_palette[color & 0xF];
        screen_color_set(color, to);
        return previous;
    }
    previous = ram[SECONDARY_PALETTE - 0x4300 + (color & 0xF)];
    if (mode == 2) ram[SECONDARY_PALETTE - 0x4300 + (color & 0xF)] = to;
    return previous;
}

// pal(p): resets one of the palettes, as pico-8 does for 0, 1 and 2
static void reset_one_palette(int16_t which) {
    // the draw palette's transparency too, as pal() does
    if (which == 0) {
        memcpy(pal_map, orig_pal_map, sizeof(pal_map));
        reset_transparency();
    }
    if (which == 1) for (uint8_t i = 0; i < 16; i++) screen_color_set(i, i);
    if (which == 2) secondary_palette_reset();
}

void p8_reset(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    draw_state_reset();
    ret_none(out, nout);
}

void p8_pal_reset(void) {
    palettes_reset();
}

int32_t p8_pal_raw(int32_t color, int32_t to, int32_t mode) {
    uint8_t previous = remap_color(((fix32_t){.bits=color}).i, ((fix32_t){.bits=to}).i, ((fix32_t){.bits=mode}).i);
    return (fix32_t){.i = previous}.bits;
}

void p8_pal(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // pico-8 resets for a nil or false palette alone too, which carts pass for "no palette"; with a color to map it
    // to, nil is color 0
    if (nargs == 0 || (nargs == 1 && (args[0].tag == RT_NIL || (args[0].tag == RT_BOOL && !args[0].b)))) {
        p8_pal_reset();
        ret_none(out, nout);
        return;
    }
    if (rt_is_table(args[0])) {
        // pal(table, mode): each key -> value pair remaps a color
        uint8_t mode = rt_arg_opt_int(args, nargs, 1, 0);
        rt_value k = RT_NIL_V, v;
        for (rt_value next; rt_next(args[0], k, &next, &v); rt_move(&k, next)) {
            if (next.tag == RT_NUM && v.tag == RT_NUM) remap_color(next.num.i, v.num.i, mode);
            rt_release(&v);
        }
        rt_release(&k);
        ret_none(out, nout);
        return;
    }
    if (nargs == 1) {
        reset_one_palette(rt_arg_int(args, nargs, 0));
        ret_none(out, nout);
        return;
    }
    uint8_t previous = remap_color(rt_arg_int(args, nargs, 0), rt_arg_opt_int(args, nargs, 1, 0),
                                   rt_arg_opt_int(args, nargs, 2, 0));
    ret_int(out, nout, previous);
}

void p8_palt(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    if (nargs >= 2) {
        uint8_t color = rt_arg_int(args, nargs, 0) & 0xF;
        // what the color was, as pico-8 gives it
        bool previous = drawstate.transparency[color] & PALT_BIT;
        drawstate.transparency[color] = rt_arg_opt_bool(args, nargs, 1, false) ? PALT_BIT : 0;
        draw_colors_changes++;
        ret_value(out, nout, RT_BOOL_V(previous));
        return;
    }
    // the mask form gives the mask it replaces, bit 15 being color 0, as the 16-bit integer pico-8 makes of it
    uint16_t previous = 0;
    for (uint8_t idx = 0; idx < 16; idx++) previous |= ((drawstate.transparency[15 - idx] & PALT_BIT) != 0) << idx;
    if (nargs == 0) {
        reset_transparency();
    } else {
        // palt(nil) is an empty mask, as pico-8 takes nil for 0
        uint16_t bits = rt_arg_opt_int(args, nargs, 0, 0);
        for (uint8_t idx = 0; idx < 16; idx++) {
            drawstate.transparency[15 - idx] = (bits >> idx) & 1 ? PALT_BIT : 0;
        }
        draw_colors_changes++;
    }
    ret_int(out, nout, (int16_t)previous);
}

// a pixel needs the call to pass where it is, nil as it may be
static bool pixel_placed(uint16_t nargs) {
    return nargs >= 2;
}

void p8_pset(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_none(out, nout);
    if (!pixel_placed(nargs)) return;
    int16_t x = rt_arg_int(args, nargs, 0);
    int16_t y = rt_arg_int(args, nargs, 1);
    _pset(x, y, pen(args, nargs, 2));
}

// pset given its values one by one rather than in an array built for it, with how many the call passes; a missing
// argument comes as nil
void p8_pset_values(rt_value x, rt_value y, rt_value color, uint16_t nargs) {
    if (!pixel_placed(nargs)) return;
    int16_t at_x = value_int(x);
    int16_t at_y = value_int(y);
    _pset(at_x, at_y, pen(&color, nargs - 2, 0));
}

// the call passes at least where the pixel is
CACHE_PROOF void p8_pset_raw(int32_t x, int32_t y, int32_t color, uint16_t nargs) {
    _pset(whole(x), whole(y), pen_of(color_bits(color, nargs, 2)).color);
}

static int16_t pget_at(int16_t x, int16_t y) {
    x -= drawstate.camera_x;
    y -= drawstate.camera_y;
    if ((uint16_t)x >= SCREEN_WIDTH || (uint16_t)y >= SCREEN_HEIGHT) return out_of_range(PGET_OUT_OF_RANGE);
    // pixels on the screen outside the clip rectangle read as 0, whatever reads off the screen give
    if (clipped(x, y)) return 0;
    return get_pixel(x, y);
}

void p8_pget(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_int(out, nout, pget_at(rt_arg_opt_int(args, nargs, 0, 0), rt_arg_opt_int(args, nargs, 1, 0)));
}

int32_t p8_pget_raw(int32_t x, int32_t y) {
    return RT_INT(pget_at(whole(x), whole(y))).num.bits;
}

void p8_sget(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_int(out, nout, _sget(rt_arg_opt_int(args, nargs, 0, 0), rt_arg_opt_int(args, nargs, 1, 0)));
}

int32_t p8_sget_raw(int32_t x, int32_t y) {
    return RT_INT(_sget(whole(x), whole(y))).num.bits;
}

void p8_sset(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    int16_t x = rt_arg_opt_int(args, nargs, 0, 0);
    int16_t y = rt_arg_opt_int(args, nargs, 1, 0);
    _sset(x, y, color_arg(args, nargs, 2, drawstate.pen_color));
    ret_none(out, nout);
}

void p8_sset_raw(int32_t x, int32_t y, int32_t color, uint16_t nargs) {
    _sset(whole(x), whole(y), color_of(color_bits(color, nargs, 2), drawstate.pen_color));
}

void p8_camera(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    rt_value previous[2] = {RT_INT(drawstate.camera_x), RT_INT(drawstate.camera_y)};
    drawstate.camera_x = rt_arg_opt_int(args, nargs, 0, 0);
    drawstate.camera_y = rt_arg_opt_int(args, nargs, 1, 0);
    rt_return(out, nout, previous, 2);
}

// clip(x, y, w, h, [clip_previous]): in screen coordinates and kept on the screen; clip_previous narrows the
// current rectangle to its overlap with this one
void p8_clip(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // the rectangle it replaces, as pico-8 gives it, which carts drawing in spans call clip() for many times a
    // frame without wanting
    if (nout != 0) {
        rt_value previous[4] = {RT_INT(drawstate.clip.x0), RT_INT(drawstate.clip.y0),
                                RT_INT(drawstate.clip.x1 - drawstate.clip.x0),
                                RT_INT(drawstate.clip.y1 - drawstate.clip.y0)};
        rt_return(out, nout, previous, 4);
    }
    // a call that doesn't pass the whole rectangle, nil as any of it may be, resets it
    if (nargs < 4) {
        clip_reset();
        return;
    }
    int16_t x = rt_arg_int(args, nargs, 0);
    int16_t y = rt_arg_int(args, nargs, 1);
    int16_t x0 = MAX(x, 0), y0 = MAX(y, 0);
    int16_t x1 = MIN(x + rt_arg_int(args, nargs, 2), SCREEN_WIDTH);
    int16_t y1 = MIN(y + rt_arg_int(args, nargs, 3), SCREEN_HEIGHT);
    if (nargs > 4 && rt_arg_opt_bool(args, nargs, 4, false)) {
        x0 = MAX(x0, drawstate.clip.x0);
        y0 = MAX(y0, drawstate.clip.y0);
        x1 = MIN(x1, drawstate.clip.x1);
        y1 = MIN(y1, drawstate.clip.y1);
    }
    // an empty rectangle keeps its corners together, so nothing is drawn
    clip_set(x0, y0, MAX(x1, x0), MAX(y1, y0));
}

// sixtieths of a second, so a frame of either rate is a whole number of them
#define CLOCK_TICKS_PER_SECOND 60
static struct {
    uint32_t ticks;
    CartClockDriver driver;
} cart_clock;

void cart_clock_start(void) {
    // pico-8 counts the frame that runs the top-level code
    cart_clock.ticks = CLOCK_TICKS_PER_SECOND / 30;
    cart_clock.driver = CART_CLOCK_FLIPS;
    frame_rate_set(30);
}

void cart_clock_main_loop_frame(uint8_t fps) {
    cart_clock.driver = CART_CLOCK_MAIN_LOOP;
    // each _update60 call counts a 60th of a second, also the two a pass at 30 makes, and a pass of _update or
    // only _draw a 30th
    cart_clock.ticks += CLOCK_TICKS_PER_SECOND / (fps == 60 ? 60 : 30);
}

void p8_flip(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // pico-8 0.2.7 moves time() on by a 30th at 30fps and by a 60th at any other rate _set_fps gives
    if (cart_clock.driver == CART_CLOCK_FLIPS) cart_clock.ticks += CLOCK_TICKS_PER_SECOND / (fps == 30 ? 30 : 60);
    flip();
    ret_none(out, nout);
}

// _set_fps(rate): paces frames at the rate, until the main loop starts and sets its own
void p8__set_fps(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    frame_rate_set(rt_arg_opt_int(args, nargs, 0, 0));
    ret_none(out, nout);
}

// holdframe(): pico-8's main loop calls it around _draw; a cart calling it sees its frames shown all the same
void p8_holdframe(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_none(out, nout);
}

// stop([message]) as an exported pico-8 binary has it, with no prompt to go back to: the message printed as print()
// prints it, then the frame stays under a bar until a button is pressed, and the cart ends
void p8_stop(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    if (nargs > 0) p8_print_cursor(args, 1);
    stop_screen_run();
}

// ---- input ----

static uint8_t buttons_mask(const uint8_t* pressed) {
    uint8_t bitfield = 0;
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) bitfield |= pressed[i] << i;
    return bitfield;
}

static bool button_pressed(int16_t idx, int16_t player, const uint8_t* pressed) {
    if (idx < 0 || idx >= BUTTON_COUNT) return false;
    if (player == 0) return pressed[idx];
    // this console has one player; the others hold only what the cart poked at 0x5f4c this frame, which btnp ignores
    if (pressed != buttons || player < 0 || player >= PLAYER_COUNT) return false;
    return ram[BUTTON_STATES + player - 0x4300] >> idx & 1;
}

// btn() also has the second player's buttons, in the next byte
int32_t p8_btn_mask(void) {
    return RT_INT(buttons_mask(buttons) | (ram[BUTTON_STATES + 1 - 0x4300] & 0x3f) << 8).num.bits;
}
int32_t p8_btnp_mask(void) { return RT_INT(buttons_mask(buttons_frame)).num.bits; }

bool p8_btn_raw(int32_t idx, int32_t player) {
    return button_pressed(((fix32_t){.bits=idx}).i, ((fix32_t){.bits=player}).i, buttons);
}

bool p8_btnp_raw(int32_t idx, int32_t player) {
    return button_pressed(((fix32_t){.bits=idx}).i, ((fix32_t){.bits=player}).i, buttons_frame);
}

bool p8_btn_value(rt_value idx, rt_value player) {
    int16_t i = rt_int_value(idx);
    int16_t p = rt_opt_int_value(player, 0);
    return button_pressed(i, p, buttons);
}

bool p8_btnp_value(rt_value idx, rt_value player) {
    int16_t i = rt_int_value(idx);
    int16_t p = rt_opt_int_value(player, 0);
    return button_pressed(i, p, buttons_frame);
}

rt_value p8_btn_args(const rt_value* args, uint16_t nargs) {
    return nargs == 0 ? RT_NUM_BITS(p8_btn_mask()) : RT_BOOL_V(p8_btn_value(args[0], rt_arg(args, nargs, 1)));
}

rt_value p8_btnp_args(const rt_value* args, uint16_t nargs) {
    return nargs == 0 ? RT_NUM_BITS(p8_btnp_mask()) : RT_BOOL_V(p8_btnp_value(args[0], rt_arg(args, nargs, 1)));
}

void p8_btn(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_value(out, nout, p8_btn_args(args, nargs));
}

void p8_btnp(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_value(out, nout, p8_btnp_args(args, nargs));
}

// _update_buttons(): the update pico-8 makes at each frame, which a cart running its own loop calls to have a press it
// has seen stop being one; each call counts as a frame towards btnp's repeats
void p8__update_buttons(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    input_update_buttons();
    ret_none(out, nout);
}

// ---- sound ----

// sfx(n, channel, offset, length), giving what pico-8 gives: the channel an sfx plays on (-1 when the music keeps
// every one it could take), -1 for stopping, and nothing for releasing a loop, for -2 as the channel, which stops sfx
// n wherever it plays, or for a channel past 3, which does nothing. An n past the sfx plays the nearest one.
rt_value p8_sfx_raw(int32_t n_bits, int32_t channel_bits, int32_t offset_bits, int32_t length_bits) {
    int16_t n = ((fix32_t){.bits=n_bits}).i;
    int16_t channel = ((fix32_t){.bits=channel_bits}).i;
    int16_t offset = ((fix32_t){.bits=offset_bits}).i;
    // pico-8 plays a negative length to the end of the sfx, as it does 0
    uint16_t length = MAX(0, ((fix32_t){.bits=length_bits}).i);
    if (channel < -2 || channel > 3) return RT_NIL_V;
    if (channel == -2) {
        sound_apply(n >= 0 ? (SoundCommand){.kind = SOUND_STOP_SFX, .sfx = MIN(n, SFX_COUNT - 1)}
                           : (SoundCommand){.kind = SOUND_STOP_ALL_SFX});
        return RT_NIL_V;
    }
    if (n == -1) {
        sound_apply(channel == CHANNEL_AUTO ? (SoundCommand){.kind = SOUND_STOP_ALL_SFX}
                                            : (SoundCommand){.kind = SOUND_STOP_CHANNEL, .channel = channel});
        return RT_INT(-1);
    }
    if (n == -2) {
        sound_apply(channel == CHANNEL_AUTO ? (SoundCommand){.kind = SOUND_RELEASE_ALL}
                                            : (SoundCommand){.kind = SOUND_RELEASE_CHANNEL, .channel = channel});
        return RT_NIL_V;
    }
    // an offset past the last note takes the channel and plays nothing; a negative one plays from the start
    uint8_t sfx = MAX(0, MIN(n, SFX_COUNT - 1));
    return RT_INT(sound_play_sfx(sfx, channel, MIN(MAX(offset, 0), NOTES_PER_SFX), length));
}

rt_value p8_sfx_args(const rt_value* args, uint16_t nargs) {
    // sfx() does nothing, where sfx(nil) plays sfx 0
    if (nargs == 0) return RT_NIL_V;
    int16_t n = rt_arg_int(args, nargs, 0);
    int16_t channel = rt_arg_int_or(args, nargs, 1, CHANNEL_AUTO);
    int16_t offset = rt_arg_opt_int(args, nargs, 2, 0);
    int16_t length = rt_arg_opt_int(args, nargs, 3, 0);
    return p8_sfx_raw(RT_INT(n).num.bits, RT_INT(channel).num.bits, RT_INT(offset).num.bits, RT_INT(length).num.bits);
}

void p8_sfx(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    rt_value played = p8_sfx_args(args, nargs);
    rt_return(out, nout, &played, played.tag != RT_NIL);
}

void p8_music(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    int16_t n = rt_arg_opt_int(args, nargs, 0, 0);
    // carts pass -1 for "no fade" and pico-8 plays it as one; a fade is only ever positive
    int16_t fade_ms = MAX(0, rt_arg_opt_int(args, nargs, 1, 0));
    int16_t reserved = rt_arg_opt_int(args, nargs, 2, 0);
    if (n < -1 || n > 63) rt_error("music: invalid pattern %d", n);
    if (n == -1) {
        sound_apply((SoundCommand){.kind = SOUND_STOP_MUSIC, .fade_ms = fade_ms});
    } else {
        sound_apply((SoundCommand){.kind = SOUND_PLAY_MUSIC, .music = {.pattern = n, .fade_ms = fade_ms, .reserved = reserved & 0xf}});
    }
    ret_none(out, nout);
}

#define SERIAL_GPIO_LAST 0x101
#define SERIAL_PCM 0x808

// serial(channel, address, length) on a pico-8 with nothing attached: the gpio pins and the delay take the bytes
// and do nothing, as on a desktop, 0x808 queues them as audio, and the host's files and streams aren't there, as
// on the BBS, so those channels and the rest take nothing. Gives the length taken, in the 1/8ths of a byte gpio
// bit strings count in.
void p8_serial(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // pico-8 gives nothing for text in place of an address with no length, and moves nothing
    if (nargs == 2 && rt_is_str(args[1])) {
        ret_none(out, nout);
        return;
    }
    int16_t channel = rt_arg_int(args, nargs, 0);
    uint16_t address = (uint16_t)rt_arg_int(args, nargs, 1);
    fix32_t length = rt_arg_num(args, nargs, 2, __ZERO);
    if (length.bits <= 0 || channel < 0 || (channel > SERIAL_GPIO_LAST && channel != SERIAL_PCM)) {
        ret_int(out, nout, 0);
        return;
    }
    ret_value(out, nout, RT_NUM_BITS(length.bits & ~0x1fff));
    if (channel != SERIAL_PCM) return;
    // whole bytes only: a stream has no partial samples
    uint8_t chunk[256];
    for (uint16_t left = length.i; left > 0;) {
        uint16_t n = MIN(left, sizeof(chunk));
        mem_read_block(address, chunk, n, memory_windows_now());
        pcm_queue(chunk, n);
        address = (uint16_t)(address + n);
        left -= n;
    }
}

// the PCM samples the mixer takes at a time, which carts keep queued to never run dry; pico-8 desktop's
#define PCM_SAMPLES_WANTED 256

void p8_stat(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    // stat() is stat(1), where stat(nil) is stat(0)
    uint8_t n = rt_arg_int_or(args, nargs, 0, 1);
    // 16..26 are deprecated aliases of 46..56
    if (n >= 16 && n <= 26) n += 30;
    switch (n) {
        case 1: case 2: { // CPU used this frame, as a share of the frame; carts draw to a budget with it
            uint32_t budget = ms_delay > 0 ? ms_delay : 1000 / 30;
            uint32_t used = now() - frame_start_time;
            ret_value(out, nout, RT_NUM_BITS((int32_t)((used << 16) / budget)));
            return;
        }
        case 6: { // the parameter load() handed this cart
            rt_value param = rt_str_new((const uint8_t*)handoff.param, strlen(handoff.param));
            ret_value(out, nout, param);
            rt_release(&param);
            return;
        }
        case 4: case 124: { // the clipboard, which nothing ever pastes into here, and the folder, the root of the carts
            rt_value text = n == 4 ? rt_str_new((const uint8_t*)"", 0) : rt_str_new((const uint8_t*)"/", 1);
            ret_value(out, nout, text);
            rt_release(&text);
            return;
        }
        case 5: // pico-8's version, as 0.2.7 numbers itself
            ret_int(out, nout, 43);
            return;
        case 7: // frames shown a second
            ret_int(out, nout, shown_rate.rate);
            return;
        case 8: // the rate frames are paced at
            ret_int(out, nout, fps);
            return;
        case 11: // displays
            ret_int(out, nout, 1);
            return;
        // the breadcrumb's label, nil without one; the cart's BBS id, nil as for a cart that isn't run from the BBS
        case 100: {
            if (handoff.breadcrumb_cart == NULL) {
                ret_value(out, nout, RT_NIL_V);
                return;
            }
            rt_value label = rt_str_new((const uint8_t*)handoff.breadcrumb, strlen(handoff.breadcrumb));
            ret_value(out, nout, label);
            rt_release(&label);
            return;
        }
        case 64: case 65: case 66: case 67: case 68: case 69: case 70: case 71: case 101:
            ret_value(out, nout, RT_NIL_V);
            return;
        // frame-by-frame mode, and files dropped onto pico-8, neither of which the console has
        case 104: case 110: case 120: case 121: case 122:
            ret_value(out, nout, RT_FALSE_V);
            return;
        // the display a cart draws for, and others pico-8 0.2.7 gives 0 for
        case 3: case 10: case 27: case 29: case 35: case 37: case 40: case 41: case 42: case 43: case 44: case 45:
        case 58: case 59: case 60: case 61: case 62: case 63: case 72: case 73: case 74: case 75: case 76: case 77:
        case 78: case 79: case 86: case 87: case 88: case 89: case 96: case 97: case 98: case 105: case 107:
        case 112: case 113: case 114: case 115: case 116: case 117: case 118: case 119: case 123:
            ret_int(out, nout, 0);
            return;
        // the devkit keyboard: this console has none, so no key is ever down and nothing was typed
        case 32: ret_int(out, nout, mouse_read().x); return;
        case 33: ret_int(out, nout, mouse_read().y); return;
        case 34: ret_int(out, nout, mouse_read().buttons); return;
        case 38: ret_int(out, nout, mouse_read().moved_x); return;
        case 39: ret_int(out, nout, mouse_read().moved_y); return;
        // the wheel, which the d-pad mouse doesn't have
        case 36: ret_int(out, nout, 0); return;
        case 28: case 30:
            ret_value(out, nout, RT_FALSE_V);
            return;
        case 31: {
            rt_value typed = rt_str_new((const uint8_t*)"", 0);
            ret_value(out, nout, typed);
            rt_release(&typed);
            return;
        }
        case 46: case 47: case 48: case 49: // sfx id on channels 0..3
            ret_int(out, nout, sound_status().sfx[n - 46]);
            return;
        case 50: case 51: case 52: case 53: // note number on channels 0..3
            ret_int(out, nout, sound_status().note[n - 50]);
            return;
        case 54: { // music pattern
            SoundStatus status = sound_status();
            ret_int(out, nout, status.music_playing ? status.pattern : -1);
            return;
        }
        case 55: { // patterns played since music() started
            SoundStatus status = sound_status();
            ret_int(out, nout, status.music_playing ? status.patterns_played : -1);
            return;
        }
        case 56: { // ticks played of the current pattern
            SoundStatus status = sound_status();
            ret_int(out, nout, status.music_playing ? (int32_t)status.pattern_ticks : -1);
            return;
        }
        case 57:
            ret_value(out, nout, RT_BOOL_V(sound_status().music_playing));
            return;
        case 102: // bbs domain; 0 when running locally
            ret_int(out, nout, 0);
            return;
        case 108: // PCM samples queued
            ret_int(out, nout, pcm_queued());
            return;
        // 111 is the same, but more on the web, where the audio needs more queued
        case 109: case 111:
            ret_int(out, nout, PCM_SAMPLES_WANTED);
            return;
        // the date and time, in UTC (80..85) or local time (90..95): year, month, day, hour, minute, second. The
        // console has no battery clock, so until its clock is set this counts from the epoch at boot
        case 80: case 81: case 82: case 83: case 84: case 85:
        case 90: case 91: case 92: case 93: case 94: case 95: {
            time_t seconds = time(NULL);
            struct tm parts;
            if (n < 90) gmtime_r(&seconds, &parts);
            else localtime_r(&seconds, &parts);
            const int fields[] = {parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min,
                                  parts.tm_sec};
            ret_int(out, nout, fields[n % 10]);
            return;
        }
    }
    // once per stat: carts can ask every frame, and printing that much stalls the console
    static uint32_t warned[256 / 32];
    if (!(warned[n / 32] & (1u << (n % 32)))) {
        warned[n / 32] |= 1u << (n % 32);
        printf("Warn: got stat(%d) which is not implemented\n", n);
    }
    ret_int(out, nout, 0);
}

// ---- persistence, time, system ----

#define CARTDATA_SLOTS 64

// an index outside the 64 slots reads 0 and writes nothing, as pico-8 0.2.7 has it
void p8_dget(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    int16_t idx = rt_arg_int(args, nargs, 0);
    ret_value(out, nout, RT_NUM_BITS(idx >= 0 && idx < CARTDATA_SLOTS ? cartdata_get(idx) : 0));
}

void p8_dset(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    int16_t idx = rt_arg_int(args, nargs, 0);
    if (idx >= 0 && idx < CARTDATA_SLOTS) cartdata_set(idx, rt_arg_num(args, nargs, 1, __ZERO).bits);
    ret_none(out, nout);
}

int32_t p8_time_value(void) {
    return (int32_t)(((uint64_t)cart_clock.ticks << 16) / CLOCK_TICKS_PER_SECOND);
}

void p8_time(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_value(out, nout, RT_NUM_BITS(p8_time_value()));
}

void p8_t(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    p8_time(out, nout, args, nargs);
}

void p8_cartdata(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    if (nargs < 1 || !rt_is_str(args[0])) rt_error("cartdata: the id must be a string");
    CartdataId id;
    if (!cartdata_id_parse(rt_str_data(args[0]), rt_str_len(args[0]), &id)) {
        rt_error("cartdata: '%.*s' isn't 1 to 64 of a-z, 0-9, _ and -", rt_str_len(args[0]), rt_str_data(args[0]));
    }
    // pico-8 saves the slot a cart opened before, if it changed, and opens the one named, the same or another, as
    // carts like poolrooms do that open their slot in more than one place
    if (cartdata_is_open()) {
        cartdata_flush();
        cartdata_close();
    }
    ret_value(out, nout, RT_BOOL_V(cartdata_open(id)));
}

void p8_menuitem(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_none(out, nout);
    // the index's high byte picks which buttons reach the callback in newer pico-8s; every button does here
    int16_t index = rt_arg_int(args, nargs, 0) & 0xff;
    // pico-8 has five slots and ignores any other index
    if (index < 1 || index > MENU_ITEM_SLOTS) return;
    if (nargs < 2 || !rt_is_str(args[1])) {
        pause_menu_clear_item(index - 1);
        return;
    }
    rt_value callback = nargs >= 3 ? args[2] : RT_NIL_V;
    pause_menu_set_item(index - 1, rt_str_data(args[1]), rt_str_len(args[1]), callback);
}

CACHE_PROOF void p8_fillp(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    fix32_t p = rt_arg_num(args, nargs, 0, __ZERO);
    int32_t previous = drawstate.fill_value;
    drawstate.fill_value = p.bits;
    // the integer bits are the 4x4 pattern, the top row in the highest nibble; 0b0.1 makes its set bits
    // transparent instead of the secondary color
    drawstate.fill_pattern = (uint16_t)p.i;
    drawstate.fill_transparent = (p.f & 0x8000) != 0;
    ret_value(out, nout, RT_NUM_BITS(previous));
}

static bool text_is(rt_value v, const char* text) {
    return rt_is_str(v) && rt_str_len(v) == strlen(text) && memcmp(rt_str_data(v), text, rt_str_len(v)) == 0;
}

// extcmd(command): what the console can do of it, as an exported pico-8 binary does: reset, pause and shutdown at the
// frame's end, going back to the breadcrumb's cart at once. Recording, screenshots, labels, the host's folder,
// file names and the window title have nowhere to go on the console, and do nothing, as on the BBS.
void p8_extcmd(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    ret_none(out, nout);
    rt_value command = rt_arg(args, nargs, 0);
    if (text_is(command, "reset")) cart_request = CART_REQUEST_RESET_AFTER_NEXT;
    else if (text_is(command, "pause")) cart_request = CART_REQUEST_PAUSE;
    else if (text_is(command, "shutdown")) cart_request = CART_REQUEST_SHUTDOWN;
    // breadcrumb is go_back's older name, which pico-8 0.2.7 still takes
    else if ((text_is(command, "go_back") || text_is(command, "breadcrumb")) && handoff.breadcrumb_cart != NULL) {
        handoff_load(handoff.breadcrumb_cart, NULL, 0, NULL, 0);
    }
}

// scoresub(): pico-8's submission of a score to the BBS, which offline, as the console always is, gives nil and 0
// whatever it is passed, as pico-8 0.2.7 does, and does nothing else
void p8_scoresub(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs) {
    rt_value offline[2] = {RT_NIL_V, RT_INT(0)};
    rt_return(out, nout, offline, 2);
}
