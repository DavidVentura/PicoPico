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

// the 8KB blocks of upper memory the sprite sheet and the screen can be moved to, at value << 8
static bool upper_block(uint8_t value) {
    return value == 0x80 || value == 0xa0 || value == 0xc0 || value == 0xe0;
}

#define GFX_ADDR_REGISTER 0x5f54
#define MAP_ADDR_REGISTER 0x5f56
#define MAP_WIDTH_REGISTER 0x5f57

static void sheet_pack(uint8_t* packed) {
    const uint8_t* pixels = graphics.game.sprite_data;
    for (uint16_t i = 0; i < 0x2000; i++) packed[i] = pixels[2 * i] | pixels[2 * i + 1] << 4;
}

static void sheet_unpack(const uint8_t* packed) {
    uint8_t* pixels = graphics.game.sprite_data;
    for (uint16_t i = 0; i < 0x2000; i++) {
        pixels[2 * i] = packed[i] & 0x0f;
        pixels[2 * i + 1] = packed[i] >> 4;
    }
}

// What peek and poke reach at 0x0000-0x1fff, and what sprites are drawn from: the block of the screen or upper memory
// 0x5f54 names, or the sheet itself, NULL while that is kept unpacked; pico-8 takes any other value for the sheet.
// 0x6000-0x7fff likewise reach where drawing goes.
static void gfx_window_update(void) {
    uint8_t value = ram[GFX_ADDR_REGISTER - 0x4300];
    gfx_window = value == 0x60 ? frontbuffer : upper_block(value) ? &upper_ram[(value << 8) - UPPER_RAM_START] : sheet_drawn;
}

// pico-8 0.2.4's screen address register: drawing goes to the 8KB at value << 8, upper memory or the sprite sheet
// (0x00); pico-8 takes any other value for the screen. The engine keeps the sheet unpacked, so while drawing goes
// there the sheet is packed into the screen's layout, and unpacked again after.
static void set_draw_target(uint8_t value) {
    bool into_sheet = value == 0x00;
    if (into_sheet && sheet_drawn == NULL) {
        sheet_pack(sheet_staging);
        sheet_drawn = sheet_staging;
    }
    if (!into_sheet && sheet_drawn != NULL) {
        sheet_unpack(sheet_drawn);
        sheet_drawn = NULL;
    }
    draw_target = into_sheet ? sheet_drawn : upper_block(value) ? &upper_ram[(value << 8) - UPPER_RAM_START] : frontbuffer;
    gfx_window_update();
}

// 0x5f56 and 0x5f57 as pico-8 0.2.7 reads them: the map at 0x1000-0x2fff (0x30-0x3f also meaning 0x10-0x1f) or in
// upper memory, any other place meaning the cart's own, and as many rows as fit before 0x2000 from the sprite sheet's
// lower half, before 0x3000 and on through that half from the map's own place, or before the end of upper memory
static void map_layout_update(void) {
    uint8_t place = ram[MAP_ADDR_REGISTER - 0x4300];
    uint8_t width_register = ram[MAP_WIDTH_REGISTER - 0x4300];
    if (place >= 0x30 && place <= 0x3f) place -= 0x20;
    if (place < 0x10 || (place >= 0x30 && place < 0x80)) place = 0x20;
    uint16_t base = place << 8;
    uint16_t width = width_register == 0 ? 256 : width_register;
    uint32_t room = place < 0x20 ? 0x2000 - base : place < 0x80 ? 0x3000 - base + 0x1000 : 0x10000 - base;
    bool own = base == 0x2000 && width == 128;
    map_layout = (MapLayout){.base = base, .width = width, .height = room / width, .own_rows = own ? 32 : 0};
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

// The hardware state pico-8 shows from 0x5f44: the random number generator's state, its high word then its low one,
// each little-endian, and then a byte of held buttons for each of 8 players. The engine keeps the first player's in
// buttons[]; a cart can poke the others' too, which btn() sees until the next frame's input.
#define RNG_STATE 0x5f44
#define BUTTON_STATES 0x5f4c
#define PLAYER_COUNT 8

static bool hardware_held(uint16_t addr) {
    return addr >= RNG_STATE && addr < BUTTON_STATES + PLAYER_COUNT;
}

static uint8_t hardware_read(uint16_t addr) {
    if (addr >= BUTTON_STATES + 1) return ram[addr - 0x4300];
    if (addr == BUTTON_STATES) {
        uint8_t held = 0;
        for (uint8_t i = 0; i < BUTTON_COUNT; i++) held |= (buttons[i] ? 1 : 0) << i;
        return held;
    }
    rt_rng rng = rt_rng_state();
    uint8_t i = addr - RNG_STATE;
    return (i < 4 ? rng.hi >> (8 * i) : rng.lo >> (8 * (i - 4))) & 0xff;
}

static void hardware_write(uint16_t addr, uint8_t value) {
    if (addr >= BUTTON_STATES + 1) {
        ram[addr - 0x4300] = value;
        return;
    }
    if (addr == BUTTON_STATES) {
        for (uint8_t i = 0; i < BUTTON_COUNT; i++) buttons[i] = value >> i & 1;
        return;
    }
    rt_rng rng = rt_rng_state();
    uint8_t i = addr - RNG_STATE;
    uint32_t* word = i < 4 ? &rng.hi : &rng.lo;
    uint8_t shift = 8 * (i % 4);
    *word = (*word & ~(0xffu << shift)) | (uint32_t)value << shift;
    rt_rng_state_set(rng);
}

static CACHE_PROOF uint8_t mem_read(uint16_t addr) {
    // the screen and the cart's own RAM below the registers first: carts read them byte by byte in loops
    if (addr >= 0x6000 && addr < UPPER_RAM_START) {
        // the frontbuffer already uses pico-8's screen layout
        return draw_target[addr - 0x6000];
    }
    if (addr >= 0x4300 && addr < DRAW_PALETTE) return ram[addr - 0x4300];
    if (addr < 0x2000) {
        const uint8_t* window = gfx_window;
        if (window != NULL) return window[addr];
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
    if (hardware_held(addr)) return hardware_read(addr);
    if (addr >= 0x4300 && addr < 0x4300 + sizeof(ram)) {
        return ram[addr - 0x4300];
    }
    if (addr >= UPPER_RAM_START) {
        return upper_ram[addr - UPPER_RAM_START];
    }
    // the draw-state registers aren't emulated
    return 0;
}

static CACHE_PROOF void mem_write(uint16_t addr, uint8_t value) {
    // as mem_read, but cart data and the registers above it act on what's written
    if (addr >= 0x6000 && addr < UPPER_RAM_START) {
        draw_target[addr - 0x6000] = value;
        return;
    }
    if (addr >= 0x4300 && addr < CARTDATA_ADDR) {
        ram[addr - 0x4300] = value;
        return;
    }
    if (addr < 0x2000) {
        uint8_t* window = gfx_window;
        if (window != NULL) {
            window[addr] = value;
            return;
        }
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
        sound_write(addr - SOUND_START, &value, 1);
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
    if (hardware_held(addr)) {
        hardware_write(addr, value);
        return;
    }
    if (addr >= 0x4300 && addr < 0x4300 + sizeof(ram)) {
        ram[addr - 0x4300] = value;
        if (addr >= CARTDATA_ADDR && addr < CARTDATA_ADDR + CARTDATA_SIZE) cartdata_touch();
        if (addr == GFX_ADDR_REGISTER) gfx_window_update();
        if (addr == SCREEN_ADDR_REGISTER) set_draw_target(value);
        if (addr == MAP_ADDR_REGISTER || addr == MAP_WIDTH_REGISTER) map_layout_update();
        return;
    }
    if (addr >= UPPER_RAM_START) {
        upper_ram[addr - UPPER_RAM_START] = value;
        return;
    }
    // writes to unemulated memory (the draw-state registers) have no effect
}

// Where the run of memory holding addr ends, among the ranges the block reads and writes treat alike: the sprite
// sheet, the map, the flags, the sound, general RAM, cart data and the registers, the screen, upper RAM.
static uint32_t block_region_end(uint16_t addr) {
    return addr < 0x2000                     ? 0x2000
           : addr < 0x3000                   ? 0x3000
           : addr < 0x3100                   ? 0x3100
           : addr < SOUND_START + SOUND_SIZE ? SOUND_START + SOUND_SIZE
           : addr < CARTDATA_ADDR            ? CARTDATA_ADDR
           : addr < 0x6000                   ? 0x6000
           : addr < UPPER_RAM_START          ? UPPER_RAM_START
                                             : 0x10000;
}

// Reads len bytes of memory from src as that many peeks would, wrapping past 0xffff, with each range the engine
// keeps as plain bytes copied whole.
static void mem_read_block(uint16_t src, uint8_t* bytes, uint16_t len) {
    while (len > 0) {
        uint16_t n = (uint16_t)MIN((uint32_t)len, block_region_end(src) - src);
        const uint8_t* window = src < 0x2000 ? gfx_window : NULL;
        if (window != NULL) {
            memcpy(bytes, &window[src], n);
        } else if (src < 0x2000) {
            for (uint16_t i = 0; i < n; i++) {
                const uint8_t* pixels = &graphics.game.sprite_data[(src + i) * 2];
                bytes[i] = pixels[0] | pixels[1] << 4;
            }
        } else if (src < 0x3000) {
            memcpy(bytes, &map_data[src - 0x2000], n);
        } else if (src < 0x3100) {
            memcpy(bytes, &graphics.game.flags[src - 0x3000], n);
        } else if (src < SOUND_START + SOUND_SIZE) {
            sound_read(src - SOUND_START, bytes, n);
        } else if (src < CARTDATA_ADDR) {
            memcpy(bytes, &ram[src - 0x4300], n);
        } else if (src < 0x6000) {
            // the registers are read from the engine's state, a byte at a time
            for (uint16_t i = 0; i < n; i++) bytes[i] = mem_read(src + i);
        } else if (src < UPPER_RAM_START) {
            memcpy(bytes, &draw_target[src - 0x6000], n);
        } else {
            memcpy(bytes, &upper_ram[src - UPPER_RAM_START], n);
        }
        src = (uint16_t)(src + n);
        bytes += n;
        len -= n;
    }
}

// Writes len bytes to memory at dst as that many pokes would, wrapping past 0xffff, with each range the engine
// keeps as plain bytes copied whole.
static void mem_write_block(uint16_t dst, const uint8_t* bytes, uint16_t len) {
    while (len > 0) {
        uint16_t n = (uint16_t)MIN((uint32_t)len, block_region_end(dst) - dst);
        uint8_t* window = dst < 0x2000 ? gfx_window : NULL;
        if (window != NULL) {
            memcpy(&window[dst], bytes, n);
        } else if (dst < 0x2000) {
            for (uint16_t i = 0; i < n; i++) {
                graphics.game.sprite_data[(dst + i) * 2] = bytes[i] & 0x0f;
                graphics.game.sprite_data[(dst + i) * 2 + 1] = bytes[i] >> 4;
            }
        } else if (dst < 0x3000) {
            memcpy(&map_data[dst - 0x2000], bytes, n);
        } else if (dst < 0x3100) {
            memcpy(&graphics.game.flags[dst - 0x3000], bytes, n);
        } else if (dst < SOUND_START + SOUND_SIZE) {
            sound_write(dst - SOUND_START, bytes, n);
        } else if (dst < CARTDATA_ADDR) {
            memcpy(&ram[dst - 0x4300], bytes, n);
        } else if (dst < 0x6000) {
            // cart data and the registers act on what's written, a byte at a time
            for (uint16_t i = 0; i < n; i++) mem_write(dst + i, bytes[i]);
        } else if (dst < UPPER_RAM_START) {
            memcpy(&draw_target[dst - 0x6000], bytes, n);
        } else {
            memcpy(&upper_ram[dst - UPPER_RAM_START], bytes, n);
        }
        dst = (uint16_t)(dst + n);
        bytes += n;
        len -= n;
    }
}

// memcpy(): overlapping ranges get memmove's result, as each chunk is read before any write reaches its bytes.
// The copy runs from the end back when the destination starts inside the source, wrapping past 0xffff as the
// addresses do, and from the start otherwise; a length int16_t holds is too short to overlap both ways.
#define MOVE_CHUNK 256
static void mem_move(uint16_t dst, uint16_t src, int16_t len) {
    assert(len >= 0);
    uint8_t chunk[MOVE_CHUNK];
    bool backwards = (uint16_t)(dst - src) < (uint16_t)len;
    for (uint16_t done = 0; done < (uint16_t)len;) {
        uint16_t n = MIN((uint16_t)len - done, MOVE_CHUNK);
        uint16_t at = backwards ? (uint16_t)len - done - n : done;
        mem_read_block((uint16_t)(src + at), chunk, n);
        mem_write_block((uint16_t)(dst + at), chunk, n);
        done += n;
    }
}

static void mem_fill(uint16_t dst, uint8_t value, uint16_t len) {
    uint8_t run[256];
    memset(run, value, sizeof(run));
    while (len > 0) {
        uint16_t n = MIN(len, sizeof(run));
        mem_write_block(dst, run, n);
        dst = (uint16_t)(dst + n);
        len -= n;
    }
}

// A cart's memory below 0x4300 as it starts, laid out as pico-8's memory map: what reload() copies back from.
#define ROM_SIZE 0x4300
static const struct {
    uint16_t start;
    uint16_t len;
    CartSectionKind kind;
} ROM_SECTIONS[] = {
    {0x0000, 0x2000, CART_GFX},
    {0x2000, 0x1000, CART_MAP},
    {0x3000, 0x0100, CART_GFF},
    {SOUND_START, SOUND_SIZE, CART_SOUND},
};

// The loaded cart's memory as it starts, kept for the cart's lifetime so reload() is a copy rather than an inflate
// of every section it reaches. Allocated by engine_init; on the console its size puts it in PSRAM.
static uint8_t* loaded_rom;

// Inflates into rom, at their places, the sections of the cart that the range from src reaches, each whole.
static void rom_fill(const GameCart* cart, uint8_t* rom, uint16_t src, uint16_t len) {
    for (uint8_t i = 0; i < sizeof(ROM_SECTIONS) / sizeof(ROM_SECTIONS[0]); i++) {
        uint16_t start = ROM_SECTIONS[i].start, end = start + ROM_SECTIONS[i].len;
        if (src >= end || src + len <= start) continue;
        cart_section_read(cart, ROM_SECTIONS[i].kind, &rom[start], ROM_SECTIONS[i].len);
    }
}

static void rom_load(const GameCart* cart) {
    rom_fill(cart, loaded_rom, 0, ROM_SIZE);
    mem_write_block(0, loaded_rom, ROM_SIZE);
}

// Copies a cart's own bytes from src, below 0x4300, to memory at dst, as reload() does. Another cart's bytes come
// from inflating just the sections the range reaches.
static void rom_copy(const GameCart* cart, uint16_t dst, uint16_t src, uint16_t len) {
    assert(src + len <= ROM_SIZE);
    if (cart == loaded_cart) {
        mem_write_block(dst, &loaded_rom[src], len);
        return;
    }
    uint8_t* rom = malloc(ROM_SIZE);
    assert(rom != NULL);
    rom_fill(cart, rom, src, len);
    mem_write_block(dst, &rom[src], len);
    free(rom);
}
