#include "native_cart_api.h"

// The pico-8 console API as called by natively compiled carts. Each function is exported to the
// ELF loader under its pico-8 name; arithmetic, tables, strings and rnd/sub/shl/shr/... live in the runtime.
// Calls with multiple return values (camera, clip, ...) return nothing: the compiler has no multiple returns.

TValue_t cart_api_cls(TVSlice_t args) {
    gfx_cls(__opt_int(args, 0, 0));
    drawstate.cursor_x = 0;
    drawstate.cursor_y = 0;
    return T_NULL;
}

TValue_t cart_api_spr(TVSlice_t args) {
    uint16_t n = __get_int(args, 0);
    int16_t x = __opt_int(args, 1, 0);
    int16_t y = __opt_int(args, 2, 0);
    fix32_t w = __opt_num(args, 3, __ONE);
    fix32_t h = __opt_num(args, 4, __ONE);
    bool flip_x = __opt_bool(args, 5, false);
    bool flip_y = __opt_bool(args, 6, false);
    render_many(&spritesheet, n, x, y, -1, flip_x, flip_y, w, h);
    return T_NULL;
}

TValue_t cart_api_sspr(TVSlice_t args) {
    int16_t sx = __get_int(args, 0);
    int16_t sy = __get_int(args, 1);
    int16_t sw = __get_int(args, 2);
    int16_t sh = __get_int(args, 3);
    int16_t dx = __get_int(args, 4);
    int16_t dy = __get_int(args, 5);
    int16_t dw = __opt_int(args, 6, sw);
    int16_t dh = __opt_int(args, 7, sh);
    render_stretched(&spritesheet, sx, sy, sw, sh, dx, dy, dw, dh);
    return T_NULL;
}

TValue_t cart_api_map(TVSlice_t args) {
    int16_t map_x = __opt_int(args, 0, 0);
    int16_t map_y = __opt_int(args, 1, 0);
    int16_t screen_x = __opt_int(args, 2, 0);
    int16_t screen_y = __opt_int(args, 3, 0);
    int16_t cells_w = __opt_int(args, 4, 128);
    int16_t cells_h = __opt_int(args, 5, 32);
    uint8_t layer_flags = __opt_int(args, 6, 0);
    // the map draw covers at most 63 cells per axis
    map(map_x, map_y, screen_x, screen_y, MIN(cells_w, 63), MIN(cells_h, 63), layer_flags);
    return T_NULL;
}

TValue_t cart_api_mget(TVSlice_t args) {
    int16_t x = __get_int(args, 0);
    int16_t y = __get_int(args, 1);
    if (x < 0 || y < 0 || x > 127 || y > 63) {
        return TNUM16(0);
    }
    return TNUM16(map_data[y*128+x]);
}

TValue_t cart_api_mset(TVSlice_t args) {
    int16_t x = __get_int(args, 0);
    int16_t y = __get_int(args, 1);
    uint8_t n = __get_int(args, 2);
    if (x < 0 || y < 0 || x > 127 || y > 63) {
        return T_NULL;
    }
    map_data[y*128+x] = n;
    return T_NULL;
}

TValue_t cart_api_fget(TVSlice_t args) {
    uint8_t flags = spritesheet.flags[__get_int(args, 0) & 0xFF];
    if (args.num < 2) {
        return TNUM16(flags);
    }
    uint8_t bit = __get_int(args, 1);
    return (flags & (1 << bit)) ? T_TRUE : T_FALSE;
}

static TValue_t buttons_query(TVSlice_t args, const uint8_t* pressed) {
    if (args.num == 0) {
        uint8_t bitfield = 0;
        for (uint8_t i = 0; i < 6; i++) {
            bitfield |= pressed[i] << i;
        }
        return TNUM16(bitfield);
    }
    int16_t idx = __get_int(args, 0);
    // there is only one player on this console; other players never have buttons held
    if (__opt_int(args, 1, 0) != 0) {
        return T_FALSE;
    }
    assert(idx >= 0 && idx < 6);
    return pressed[idx] ? T_TRUE : T_FALSE;
}

TValue_t cart_api_btn(TVSlice_t args) {
    return buttons_query(args, buttons);
}

TValue_t cart_api_btnp(TVSlice_t args) {
    return buttons_query(args, buttons_frame);
}

TValue_t cart_api_line(TVSlice_t args) {
    int16_t x0 = __opt_int(args, 0, drawstate.line_x);
    int16_t y0 = __opt_int(args, 1, drawstate.line_y);
    int16_t x1 = __opt_int(args, 2, 0);
    int16_t y1 = __opt_int(args, 3, 0);
    uint8_t color = __opt_int(args, 4, drawstate.pen_color);
    drawstate.pen_color = color;
    drawstate.line_x = x1;
    drawstate.line_y = y1;
    gfx_line(x0-drawstate.camera_x, y0-drawstate.camera_y, x1-drawstate.camera_x, y1-drawstate.camera_y, color);
    return T_NULL;
}

TValue_t cart_api_rect(TVSlice_t args) {
    int16_t x0 = __get_int(args, 0);
    int16_t y0 = __get_int(args, 1);
    int16_t x1 = __get_int(args, 2);
    int16_t y1 = __get_int(args, 3);
    uint8_t color = __opt_int(args, 4, drawstate.pen_color);
    drawstate.pen_color = color;
    gfx_rect(x0-drawstate.camera_x, y0-drawstate.camera_y, x1-drawstate.camera_x, y1-drawstate.camera_y, color);
    return T_NULL;
}

TValue_t cart_api_rectfill(TVSlice_t args) {
    int16_t x0 = __get_int(args, 0);
    int16_t y0 = __get_int(args, 1);
    int16_t x1 = __get_int(args, 2);
    int16_t y1 = __get_int(args, 3);
    uint8_t color = __opt_int(args, 4, drawstate.pen_color);
    drawstate.pen_color = color;
    gfx_rectfill(x0-drawstate.camera_x, y0-drawstate.camera_y, x1-drawstate.camera_x, y1-drawstate.camera_y, color);
    return T_NULL;
}

TValue_t cart_api_circ(TVSlice_t args) {
    int16_t x = __get_int(args, 0);
    int16_t y = __get_int(args, 1);
    int16_t r = __opt_int(args, 2, 4);
    uint8_t color = __opt_int(args, 3, drawstate.pen_color);
    drawstate.pen_color = color;
    gfx_circle(x-drawstate.camera_x, y-drawstate.camera_y, r, color);
    return T_NULL;
}

TValue_t cart_api_circfill(TVSlice_t args) {
    int16_t x = __get_int(args, 0);
    int16_t y = __get_int(args, 1);
    int16_t r = __opt_int(args, 2, 4);
    uint8_t color = __opt_int(args, 3, drawstate.pen_color);
    drawstate.pen_color = color;
    gfx_circlefill(x-drawstate.camera_x, y-drawstate.camera_y, r, color);
    return T_NULL;
}

TValue_t cart_api_oval(TVSlice_t args) {
    int16_t x0 = __get_int(args, 0);
    int16_t y0 = __get_int(args, 1);
    int16_t x1 = __get_int(args, 2);
    int16_t y1 = __get_int(args, 3);
    uint8_t color = __opt_int(args, 4, drawstate.pen_color);
    drawstate.pen_color = color;
    gfx_oval(x0-drawstate.camera_x, y0-drawstate.camera_y, x1-drawstate.camera_x, y1-drawstate.camera_y, color);
    return T_NULL;
}

TValue_t cart_api_ovalfill(TVSlice_t args) {
    int16_t x0 = __get_int(args, 0);
    int16_t y0 = __get_int(args, 1);
    int16_t x1 = __get_int(args, 2);
    int16_t y1 = __get_int(args, 3);
    uint8_t color = __opt_int(args, 4, drawstate.pen_color);
    drawstate.pen_color = color;
    gfx_ovalfill(x0-drawstate.camera_x, y0-drawstate.camera_y, x1-drawstate.camera_x, y1-drawstate.camera_y, color);
    return T_NULL;
}

TValue_t cart_api_print(TVSlice_t args) {
    // pico-8 prints any value, numbers and booleans included
    TValue_t gc text = tostring(__opt_value(args, 0, T_NULL));
    Str_t* s = GETSTRP(text);
    if (args.num < 3) {
        // without coordinates, print at the cursor and move it to the next line
        uint8_t color = __opt_int(args, 1, drawstate.pen_color);
        _print((const char*)s->data, s->len, drawstate.cursor_x, drawstate.cursor_y, color);
        drawstate.cursor_y += 6;
        return T_NULL;
    }
    int16_t x = __get_int(args, 1);
    int16_t y = __get_int(args, 2);
    uint8_t color = __opt_int(args, 3, drawstate.pen_color);
    return TNUM16(_print((const char*)s->data, s->len, x-drawstate.camera_x, y-drawstate.camera_y, color) + drawstate.camera_x);
}

TValue_t cart_api_cursor(TVSlice_t args) {
    drawstate.cursor_x = __opt_int(args, 0, 0);
    drawstate.cursor_y = __opt_int(args, 1, 0);
    drawstate.pen_color = __opt_int(args, 2, drawstate.pen_color);
    return T_NULL;
}

TValue_t cart_api_color(TVSlice_t args) {
    uint8_t old_color = drawstate.pen_color;
    drawstate.pen_color = __opt_int(args, 0, 6);
    return TNUM16(old_color);
}

TValue_t cart_api_pal(TVSlice_t args) {
    if (args.num == 0) {
        memcpy(pal_map, orig_pal_map, sizeof(orig_pal_map));
        reset_transparency();
        return T_NULL;
    }
    pal_map[__get_int(args, 0) & 0xF] = __get_int(args, 1) & 0xF;
    return T_NULL;
}

TValue_t cart_api_palt(TVSlice_t args) {
    if (args.num == 0) {
        reset_transparency();
        return T_NULL;
    }
    if (args.num == 1) {
        uint16_t bits = __get_int(args, 0);
        // bit 15 is color 0
        for (uint8_t idx = 0; idx < 16; idx++) {
            drawstate.transparent[15 - idx] = (bits >> idx) & 1;
        }
        return T_NULL;
    }
    drawstate.transparent[__get_int(args, 0) & 0xF] = __get_bool(args, 1);
    return T_NULL;
}

TValue_t cart_api_pset(TVSlice_t args) {
    int16_t x = __get_int(args, 0);
    int16_t y = __get_int(args, 1);
    _pset(x, y, __opt_int(args, 2, drawstate.pen_color));
    return T_NULL;
}

TValue_t cart_api_pget(TVSlice_t args) {
    int16_t x = __get_int(args, 0) - drawstate.camera_x;
    int16_t y = __get_int(args, 1) - drawstate.camera_y;
    if (x < 0 || y < 0 || x >= SCREEN_WIDTH || y >= SCREEN_HEIGHT) {
        return TNUM16(0);
    }
    return TNUM16(get_pixel(x, y));
}

TValue_t cart_api_sget(TVSlice_t args) {
    return TNUM16(_sget(__get_int(args, 0), __get_int(args, 1)));
}

TValue_t cart_api_sset(TVSlice_t args) {
    int16_t x = __get_int(args, 0);
    int16_t y = __get_int(args, 1);
    uint8_t color = __opt_int(args, 2, drawstate.pen_color);
    if (x >= 0 && x < 128 && y >= 0 && y < 128) {
        spritesheet.sprite_data[y*128+x] = color;
    }
    return T_NULL;
}

TValue_t cart_api_camera(TVSlice_t args) {
    drawstate.camera_x = __opt_int(args, 0, 0);
    drawstate.camera_y = __opt_int(args, 1, 0);
    return T_NULL;
}

TValue_t cart_api_clip(TVSlice_t args) {
    if (args.num == 0) {
        drawstate.clip_x = 0;
        drawstate.clip_y = 0;
        drawstate.clip_w = SCREEN_WIDTH;
        drawstate.clip_h = SCREEN_HEIGHT;
        return T_NULL;
    }
    uint8_t x = __get_int(args, 0);
    uint8_t y = __get_int(args, 1);
    if (__opt_bool(args, 4, false)) {
        x += drawstate.clip_x;
        y += drawstate.clip_y;
    }
    drawstate.clip_x = x;
    drawstate.clip_y = y;
    drawstate.clip_w = __get_int(args, 2);
    drawstate.clip_h = __get_int(args, 3);
    return T_NULL;
}

TValue_t cart_api_poke(TVSlice_t args) {
    uint16_t addr = __get_int(args, 0);
    for (uint16_t i = 1; i < args.num; i++) {
        uint16_t target = addr + i - 1;
        uint8_t value = __get_int(args, i);
        if (target >= 0x4300 && target < 0x4300 + sizeof(ram)) {
            ram[target - 0x4300] = value;
            continue;
        }
        // draw-state registers (screen mode, palettes, ...) aren't emulated; the write has no effect
        if (target >= 0x5f00 && target <= 0x5fff) {
            printf("Warn: poke(0x%x) to unemulated draw state\n", target);
            continue;
        }
        printf("poke(0x%x) outside emulated memory\n", target);
        abort();
    }
    return T_NULL;
}

TValue_t cart_api_dget(TVSlice_t args) {
    uint8_t idx = __get_int(args, 0);
    assert(idx < 64);
    return TNUM(fix32_from_bits(cartdata[idx]));
}

TValue_t cart_api_dset(TVSlice_t args) {
    uint8_t idx = __get_int(args, 0);
    assert(idx < 64);
    cartdata[idx] = fix32_to_bits(__get_num(args, 1));
    return T_NULL;
}

TValue_t cart_api_sfx(TVSlice_t args) {
    int16_t n = __get_int(args, 0);
    int16_t channel = __opt_int(args, 1, -1);
    // -2 releases looping on the channel playing n; the engine doesn't loop sfx, so they already end on their own
    if (channel == -2) {
        return T_NULL;
    }
    assert(channel >= -1 && channel < 4);
    if (n == -1) {
        for (uint8_t i = 0; i < 4; i++) {
            if (channel != -1 && channel != i) continue;
            channels[i].sfx    = NULL;
            channels[i].sfx_id = 0;
            channels[i].offset = 0;
            channels[i].phi    = __ZERO;
        }
        return T_NULL;
    }
    assert(n >= 0 && n < 64);
    if (channel == -1) {
        for (uint8_t i = 0; i < 4; i++) {
            if (channels[i].sfx == NULL) {
                channel = i;
                break;
            }
        }
        if (channel == -1) {
            printf("no empty channels! kicking sfx from #0\n");
            channel = 0;
        }
    }
    channels[channel].offset = 0;
    channels[channel].sfx    = &sfx[n];
    channels[channel].sfx_id = n;
    channels[channel].phi    = __ZERO;
    return T_NULL;
}

TValue_t cart_api_stat(TVSlice_t args) {
    uint8_t n = __get_int(args, 0);
    // 16..26 are deprecated aliases of 46..56
    if (n >= 16 && n <= 26) n += 30;
    switch (n) {
        case 49: // sfx id on channel 3
            return TNUM16(channels[3].sfx == NULL ? -1 : channels[3].sfx_id);
        case 53: // note number on channel 3
            if (channels[3].sfx == NULL) return TNUM16(-1);
            return TNUM16(channels[3].offset / (SAMPLES_PER_DURATION * channels[3].sfx->duration));
        case 102: // bbs domain; 0 when running locally
            return TNUM16(0);
    }
    printf("Warn: got stat(%d) which is not implemented\n", n);
    return TNUM16(0);
}

TValue_t cart_api_flip(TVSlice_t args) {
    flip();
    return T_NULL;
}

TValue_t cart_api_srand(TVSlice_t args) {
    srand(fix32_to_bits(__get_num(args, 0)));
    return T_NULL;
}

// cartdata persistence, the pause menu, fill patterns and music aren't implemented by the engine
TValue_t cart_api_cartdata(TVSlice_t args) {
    return T_NULL;
}

TValue_t cart_api_menuitem(TVSlice_t args) {
    return T_NULL;
}

TValue_t cart_api_fillp(TVSlice_t args) {
    return T_NULL;
}

TValue_t cart_api_music(TVSlice_t args) {
    return T_NULL;
}

TValue_t cart_api_time(void) {
    uint32_t ms = now() - bootup_time;
    return TNUM(fix32_from_parts(ms / 1000, ((ms % 1000) << 16) / 1000));
}
