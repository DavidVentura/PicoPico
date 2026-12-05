#include "rt.h"

// pico-8's memory map, which peek, poke, memcpy and print's poke commands go through

// The engine keeps its state unpacked (one byte per sprite pixel, map cells in a 128x64 array), so the
// documented memory layout is translated on access rather than stored.

#define SCREEN_ADDR_REGISTER 0x5f55
#define SCREEN_MODE_REGISTER 0x5f2c
// where print's lines start: cursor() and print with coordinates set it
#define PRINT_MARGIN 0x5f24
#define DRAW_PALETTE 0x5f00
#define SCREEN_PALETTE 0x5f10
// the secondary palette: a pair of colors for each color, which fill patterns applied to sprites draw with
#define SECONDARY_PALETTE 0x5f60
// tline's map wrap, in cells (0 for 256), and the cells added after wrapping
#define TLINE_WRAP 0x5f38
#define TLINE_OFFSET 0x5f3a
// fillp's flags, in the fraction: the pattern also applies to sprites, or recolors shapes through the secondary palette
#define FILL_SPRITES 0x4000
#define FILL_SECONDARY_GLOBALLY 0x2000

// pico-8 0.2.4's screen address register: drawing goes to the 8KB at value << 8
static void set_draw_target(uint8_t value) {
    if (value == 0x60) {
        draw_target = frontbuffer;
        return;
    }
    // the sprite sheet is kept unpacked, so of the rest only upper memory has the screen's layout
    if (value < 0x80 || value > 0xe0) rt_error("poke(0x5f55, 0x%02x): drawing goes to the screen or upper memory only", value);
    draw_target = &upper_ram[(value << 8) - UPPER_RAM_START];
}

// The draw state pico-8 keeps at 0x5f20-0x5f3f, which the engine holds unpacked in drawstate. Clip is stored as
// its corners, camera and the line's end as little-endian 16-bit numbers, and the fill pattern's fraction bits
// (transparency, sprites, secondary palette) as bits 0-2 of 0x5f33.
static bool draw_state_held(uint16_t addr) {
    return (addr >= 0x5f20 && addr <= 0x5f23) || (addr >= 0x5f25 && addr <= 0x5f2b) ||
           (addr >= 0x5f31 && addr <= 0x5f33) || (addr >= 0x5f3c && addr <= 0x5f3f);
}

// A byte pico-8 keeps in plain memory, such as a register, for the engine reading or setting it as itself; peek
// and poke are a cart's, and go through checks for every kind of memory that the engine knows it doesn't need.
static inline uint8_t* ram_byte(uint16_t addr) {
    assert(addr >= 0x4300 && addr < 0x6000 && !draw_state_held(addr));
    return &ram[addr - 0x4300];
}

static uint8_t draw_state_read(uint16_t addr) {
    uint16_t fraction = (uint16_t)drawstate.fill_value;
    switch (addr) {
        case 0x5f20: case 0x5f21: case 0x5f22: case 0x5f23: return drawstate.clip_corners[addr - 0x5f20];
        case 0x5f25: return drawstate.pen_color | drawstate.fill_secondary << 4;
        case 0x5f26: return drawstate.cursor_x;
        case 0x5f27: return drawstate.cursor_y;
        case 0x5f28: return (uint16_t)drawstate.camera_x & 0xff;
        case 0x5f29: return (uint16_t)drawstate.camera_x >> 8;
        case 0x5f2a: return (uint16_t)drawstate.camera_y & 0xff;
        case 0x5f2b: return (uint16_t)drawstate.camera_y >> 8;
        case 0x5f31: return drawstate.fill_pattern & 0xff;
        case 0x5f32: return drawstate.fill_pattern >> 8;
        case 0x5f33: return (fraction >> 15 & 1) | (fraction >> 13 & 2) | (fraction >> 11 & 4);
        case 0x5f3c: return drawstate.line_x & 0xff;
        case 0x5f3d: return drawstate.line_x >> 8;
        case 0x5f3e: return drawstate.line_y & 0xff;
        case 0x5f3f: return drawstate.line_y >> 8;
    }
    abort();
}

static void draw_state_write(uint16_t addr, uint8_t value) {
    uint16_t pattern = drawstate.fill_pattern;
    uint16_t fraction = (uint16_t)drawstate.fill_value;
    switch (addr) {
        case 0x5f20: case 0x5f21: case 0x5f22: case 0x5f23: {
            uint8_t corners[4];
            memcpy(corners, drawstate.clip_corners, sizeof(corners));
            corners[addr - 0x5f20] = value;
            clip_set(corners[0], corners[1], corners[2], corners[3]);
            break;
        }
        case 0x5f25: drawstate.pen_color = value & 0x0f; drawstate.fill_secondary = value >> 4; break;
        case 0x5f26: drawstate.cursor_x = value; break;
        case 0x5f27: drawstate.cursor_y = value; break;
        case 0x5f28: drawstate.camera_x = (int16_t)(((uint16_t)drawstate.camera_x & 0xff00) | value); break;
        case 0x5f29: drawstate.camera_x = (int16_t)(((uint16_t)drawstate.camera_x & 0x00ff) | value << 8); break;
        case 0x5f2a: drawstate.camera_y = (int16_t)(((uint16_t)drawstate.camera_y & 0xff00) | value); break;
        case 0x5f2b: drawstate.camera_y = (int16_t)(((uint16_t)drawstate.camera_y & 0x00ff) | value << 8); break;
        case 0x5f31: pattern = (pattern & 0xff00) | value; break;
        case 0x5f32: pattern = (pattern & 0x00ff) | value << 8; break;
        case 0x5f33: fraction = (value & 1) << 15 | (value & 2) << 13 | (value & 4) << 11; break;
        case 0x5f3c: drawstate.line_x = (drawstate.line_x & 0xff00) | value; break;
        case 0x5f3d: drawstate.line_x = (drawstate.line_x & 0x00ff) | value << 8; break;
        case 0x5f3e: drawstate.line_y = (drawstate.line_y & 0xff00) | value; break;
        case 0x5f3f: drawstate.line_y = (drawstate.line_y & 0x00ff) | value << 8; break;
        default: abort();
    }
    // the fill pattern is kept as fillp's argument too, which fillp() hands back
    drawstate.fill_pattern = pattern;
    drawstate.fill_value = (int32_t)((uint32_t)pattern << 16 | fraction);
    drawstate.fill_transparent = (fraction & 0x8000) != 0;
}

static CACHE_PROOF uint8_t mem_read(uint16_t addr) {
    if (addr < 0x2000) {
        // sprite sheet: two pixels per byte, low nibble on the left
        uint16_t pixel = addr * 2;
        return graphics.game.sprite_data[pixel] | (graphics.game.sprite_data[pixel + 1] << 4);
    }
    if (addr < 0x3000) {
        return map_data[addr - 0x2000];
    }
    if (addr < 0x3100) {
        return graphics.game.flags[addr - 0x3000];
    }
    if (addr < SOUND_START + SOUND_SIZE) {
        return sound_mem[addr - SOUND_START];
    }
    // the palettes and screen mode are part of the drawing state, which the pause menu sets aside
    if (addr >= DRAW_PALETTE && addr < DRAW_PALETTE + 16) {
        uint8_t c = addr - DRAW_PALETTE;
        return pal_map[c] | (drawstate.transparent[c] ? 0x10 : 0);
    }
    if (addr >= SCREEN_PALETTE && addr < SCREEN_PALETTE + 16) return screen_palette[addr - SCREEN_PALETTE];
    if (addr == SCREEN_MODE_REGISTER) return drawstate.screen_mode;
    if (draw_state_held(addr)) return draw_state_read(addr);
    if (addr >= 0x4300 && addr < 0x4300 + sizeof(ram)) {
        return ram[addr - 0x4300];
    }
    if (addr >= UPPER_RAM_START) {
        return upper_ram[addr - UPPER_RAM_START];
    }
    if (addr >= 0x6000) {
        // the frontbuffer already uses pico-8's screen layout
        return frontbuffer[addr - 0x6000];
    }
    // the draw-state registers aren't emulated
    return 0;
}

static CACHE_PROOF void mem_write(uint16_t addr, uint8_t value) {
    if (addr < 0x2000) {
        uint16_t pixel = addr * 2;
        graphics.game.sprite_data[pixel] = value & 0x0f;
        graphics.game.sprite_data[pixel + 1] = value >> 4;
        // the lower half of the sprite sheet is shared with the bottom half of the map
        return;
    }
    if (addr < 0x3000) {
        map_data[addr - 0x2000] = value;
        return;
    }
    if (addr < 0x3100) {
        graphics.game.flags[addr - 0x3000] = value;
        return;
    }
    if (addr < SOUND_START + SOUND_SIZE) {
        sound_poke(addr - SOUND_START, value);
        return;
    }
    // a draw palette entry is the color drawn instead, with 0x10 set for a color palt makes transparent
    if (addr >= DRAW_PALETTE && addr < DRAW_PALETTE + 16) {
        uint8_t c = addr - DRAW_PALETTE;
        pal_map[c] = value & 0x0f;
        drawstate.transparent[c] = (value & 0x10) != 0;
        draw_colors_changes++;
        return;
    }
    if (addr >= SCREEN_PALETTE && addr < SCREEN_PALETTE + 16) {
        screen_color_set(addr - SCREEN_PALETTE, value);
        return;
    }
    if (addr == SCREEN_MODE_REGISTER) {
        drawstate.screen_mode = value;
        return;
    }
    if (draw_state_held(addr)) {
        draw_state_write(addr, value);
        return;
    }
    if (addr >= 0x4300 && addr < 0x4300 + sizeof(ram)) {
        ram[addr - 0x4300] = value;
        if (addr >= CARTDATA_ADDR && addr < CARTDATA_ADDR + CARTDATA_SIZE) cartdata_touch();
        if (addr == SCREEN_ADDR_REGISTER) set_draw_target(value);
        return;
    }
    if (addr >= UPPER_RAM_START) {
        upper_ram[addr - UPPER_RAM_START] = value;
        return;
    }
    if (addr >= 0x6000) {
        frontbuffer[addr - 0x6000] = value;
        return;
    }
    // writes to unemulated memory (the draw-state registers) have no effect
}

// Copies a cart's own bytes from src, below 0x4300, to memory at dst, as reload() does: each range of the
// cart's memory comes from the section that holds it.
static void rom_copy(const GameCart* cart, uint16_t dst, uint16_t src, uint16_t len) {
    static const struct {
        uint16_t start;
        CartSectionKind kind;
    } regions[] = {{0x0000, CART_GFX}, {0x2000, CART_MAP}, {0x3000, CART_GFF}, {SOUND_START, CART_SOUND}, {0x4300, 0}};
    uint8_t chunk[128];
    while (len > 0) {
        uint8_t r = 0;
        while (src >= regions[r + 1].start) r++;
        assert(regions[r + 1].start <= 0x4300 && src < 0x4300);
        uint16_t n = MIN(MIN(len, sizeof(chunk)), regions[r + 1].start - src);
        cart_section_read(cart, regions[r].kind, src - regions[r].start, chunk, n);
        for (uint16_t i = 0; i < n; i++) mem_write(dst + i, chunk[i]);
        dst += n;
        src += n;
        len -= n;
    }
}
