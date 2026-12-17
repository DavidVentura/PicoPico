#include <assert.h>
#include <string.h>
#include "src/main.c"
#include "builtins.h"

// the frame the last gfx_flip showed, in the colors the display shows it in
static color_t shown_frame[SCREEN_WIDTH * SCREEN_HEIGHT];
void gfx_flip(void) {
    const Presentation shown = presentation_now();
    for (uint8_t y = 0; y < SCREEN_HEIGHT; y++) {
        for (uint8_t x = 0; x < SCREEN_WIDTH; x++) {
            shown_frame[y * SCREEN_WIDTH + x] = shown_color(frontbuffer, &shown, palette, x, y);
        }
    }
}
// what the tests hold on the hardware at the next read, after any scripted reads, one each
static InputRead hardware;
static const InputRead* scripted;
static uint8_t scripted_left;
InputRead handle_input(void) {
    if (scripted_left == 0) return hardware;
    scripted_left--;
    return *scripted++;
}

// the defaults the compiler passes for missing arguments, from the same list it reads them from, where the count an
// entry may take last has none
#define COUNT 0
#define NUM(number) ((int32_t)((number) * 65536))
#define VALUE 0
#define ARGS 0
#define NUMS(number) NUM(number)
#define DIRECT_DEFAULTS(name, symbol, result, fewest, most, ...) {#symbol, {__VA_ARGS__}},
static const struct {
    const char* symbol;
    int32_t defaults[11];
} direct_defaults[] = {CONSOLE_DIRECT_API(DIRECT_DEFAULTS)};

// argument i of a raw call, as the compiler passes it
static int32_t raw_arg(const char* symbol, const rt_value* args, uint16_t nargs, uint16_t i) {
    if (i < nargs) return args[i].num.bits;
    for (size_t k = 0; k < sizeof(direct_defaults) / sizeof(direct_defaults[0]); k++) {
        if (strcmp(direct_defaults[k].symbol, symbol) == 0) return direct_defaults[k].defaults[i];
    }
    assert(!"no such direct entry");
    return 0;
}

static void compare_print(rt_value value, uint16_t nargs) {
    engine_boot_look();
    gfx_cls(0);
    drawstate.camera_x = 3;
    drawstate.camera_y = 2;
    drawstate.cursor_x = 8;
    drawstate.cursor_y = 10;
    // as cursor(8, 10) leaves it: a new line at the cursor goes back to the margin
    ram[PRINT_MARGIN - 0x4300] = 8;
    const DrawState_t initial = drawstate;
    rt_value args[] = {value, RT_INT(7), RT_INT(9), RT_INT(8), RT_INT(100)};
    const uint16_t strings = rt_debug_strings_used();
    const uint16_t tables = rt_debug_tables_used();
    rt_value results[2];
    p8_print(results, 2, args, nargs);
    assert(rt_debug_tables_used() == tables);
    assert(rt_debug_strings_used() == strings);
    // where the text ended, in both forms: its right edge, and the line below it, where the cursor goes
    assert(results[0].tag == RT_NUM && results[1].tag == RT_NUM);
    assert(results[1].num.i == drawstate.cursor_y);
    // printing moves the cursor under the text, as pico-8 does: with coordinates, also to them
    assert(drawstate.cursor_x == (nargs < 3 ? initial.cursor_x : 7));
    assert(drawstate.cursor_y == (nargs < 3 ? initial.cursor_y : 9) + 6);
    const DrawState_t expected = drawstate;
    palidx_t pixels[sizeof(frontbuffer)];
    memcpy(pixels, frontbuffer, sizeof(pixels));
    drawstate = initial;
    gfx_cls(0);
    assert((nargs < 3 ? p8_print_cursor(args, nargs) : p8_print_at(args, nargs)) == results[0].num.bits);
    assert(memcmp(pixels, frontbuffer, sizeof(pixels)) == 0);
    assert(memcmp(&expected, &drawstate, sizeof(drawstate)) == 0);
    assert(rt_debug_strings_used() == strings);
    drawstate = initial;
    p8_print(NULL, RT_MULTRET, args, nargs);
    rt_value inline_values[RT_EXPAND_INLINE];
    uint16_t count;
    rt_value* values = rt_expand_results(inline_values, 0, &count);
    assert(count == 2);
    assert(values[0].num.bits == results[0].num.bits && values[1].num.bits == results[1].num.bits);
    rt_expand_end(values, inline_values, 0, count);
}

static void compare_buttons(void) {
    memset(buttons, 0, sizeof(buttons));
    memset(buttons_frame, 0, sizeof(buttons_frame));
    buttons[0] = buttons[5] = buttons[6] = 1;
    buttons_frame[1] = 1;
    assert(p8_btn_mask() == RT_INT(97).num.bits);
    assert(p8_btnp_mask() == RT_INT(2).num.bits);
    assert(p8_btn_raw(RT_INT(6).num.bits, 0));
    assert(!p8_btnp_raw(RT_INT(6).num.bits, 0));
    for (int16_t i = -1; i <= BUTTON_COUNT; i++) {
        for (int16_t player = 0; player <= 1; player++) {
            rt_value args[] = {RT_INT(i), RT_INT(player), RT_INT(99)};
            for (uint16_t n = 0; n <= 3; n++) {
                rt_value normal = RT_NIL_V, pressed = RT_NIL_V;
                p8_btn(&normal, 1, args, n);
                p8_btnp(&pressed, 1, args, n);
                rt_value ordinary = p8_btn_args(args, n), edge = p8_btnp_args(args, n);
                assert(rt_same(normal, ordinary));
                assert(rt_same(pressed, edge));
                if (n != 0) {
                    assert(normal.tag == RT_BOOL && pressed.tag == RT_BOOL);
                    assert(normal.b == p8_btn_raw(args[0].num.bits, raw_arg("p8_btn_raw", args, n, 1)));
                    assert(pressed.b == p8_btnp_raw(args[0].num.bits, raw_arg("p8_btnp_raw", args, n, 1)));
                }
            }
        }
    }
    assert(p8_btn_value(RT_NIL_V, RT_NIL_V));
    assert(p8_btn_value(RT_NIL_V, RT_FALSE_V));
    // pico-8 reads a boolean, or text that isn't a number, as 0, and a number's text as that number
    assert(p8_btn_value(RT_NIL_V, RT_TRUE_V));
    assert(p8_btn_value(RT_TRUE_V, RT_FALSE_V));
    rt_value one = rt_str_new((const uint8_t*)"1", 1), word = rt_str_new((const uint8_t*)"x", 1);
    assert(!p8_btn_value(RT_INT(0), one));
    assert(p8_btn_value(word, RT_NIL_V));
    rt_release(&one);
    rt_release(&word);
}

static void compare_sprites(void) {
    for (uint16_t i = 0; i < sizeof(graphics.game.sprite_data); i++) graphics.game.sprite_data[i] = 1 + i % 15;
    rt_value args[] = {RT_INT(0), RT_INT(7), RT_INT(9), RT_NUM_BITS(0x18000), RT_INT(1), RT_FALSE_V, RT_TRUE_V};
    for (uint16_t n = 0; n <= 7; n++) {
        engine_boot_look();
        gfx_cls(0);
        p8_spr(NULL, 0, args, n);
        palidx_t pixels[sizeof(frontbuffer)];
        memcpy(pixels, frontbuffer, sizeof(pixels));
        gfx_cls(0);
        p8_spr_args(args, n);
        assert(memcmp(pixels, frontbuffer, sizeof(pixels)) == 0);
        if (n <= 5) {
            gfx_cls(0);
            p8_spr_raw(raw_arg("p8_spr_raw", args, n, 0), raw_arg("p8_spr_raw", args, n, 1),
                       raw_arg("p8_spr_raw", args, n, 2), raw_arg("p8_spr_raw", args, n, 3),
                       raw_arg("p8_spr_raw", args, n, 4), n);
            assert(memcmp(pixels, frontbuffer, sizeof(pixels)) == 0);
        }
        gfx_cls(0);
        rt_value given[7];
        for (uint16_t i = 0; i < 7; i++) given[i] = rt_arg(args, n, i);
        p8_spr_values(given[0], given[1], given[2], given[3], given[4], given[5], given[6], n);
        assert(memcmp(pixels, frontbuffer, sizeof(pixels)) == 0);
    }
    // a width the call passes reads its height too, which it passes as nil or not at all: 0, as pico-8 has it, where
    // a call passing neither draws one sprite
    rt_value sized[] = {RT_INT(1), RT_INT(7), RT_INT(9), RT_INT(1), RT_NIL_V};
    for (uint16_t n = 3; n <= 5; n++) {
        gfx_cls(0);
        p8_spr(NULL, 0, sized, n);
        palidx_t blank[sizeof(frontbuffer)] = {0};
        assert((memcmp(blank, frontbuffer, sizeof(blank)) == 0) == (n > 3));
        gfx_cls(0);
        p8_spr_values(sized[0], sized[1], sized[2], rt_arg(sized, n, 3), RT_NIL_V, RT_NIL_V, RT_NIL_V, n);
        assert((memcmp(blank, frontbuffer, sizeof(blank)) == 0) == (n > 3));
    }
    // sspr's direct entry takes its arguments as values, missing ones nil, with dw and dh the source's size then
    rt_value stretch[] = {RT_INT(3), RT_INT(2), RT_INT(9), RT_INT(5), RT_INT(20), RT_INT(30), RT_INT(-14), RT_INT(11),
                          RT_TRUE_V, RT_FALSE_V};
    for (uint16_t n = 6; n <= 10; n++) {
        engine_boot_look();
        gfx_cls(0);
        p8_sspr(NULL, 0, stretch, n);
        palidx_t pixels[sizeof(frontbuffer)];
        memcpy(pixels, frontbuffer, sizeof(pixels));
        gfx_cls(0);
        rt_value given[10];
        for (uint16_t i = 0; i < 10; i++) given[i] = rt_arg(stretch, n, i);
        p8_sspr_values(given[0], given[1], given[2], given[3], given[4], given[5], given[6], given[7], given[8],
                       given[9], n);
        assert(memcmp(pixels, frontbuffer, sizeof(pixels)) == 0);
    }
}

static void compare_palettes(void) {
    rt_value args[] = {RT_INT(2), RT_INT(5), RT_INT(1), RT_INT(99)};
    for (uint16_t n = 0; n <= 4; n++) {
        engine_boot_look();
        pal_map[1] = 7;
        drawstate.transparency[3] = PALT_BIT;
        p8_pal(NULL, 0, args, n);
        uint8_t expected_map[sizeof(pal_map)];
        color_t expected_palette[sizeof(palette) / sizeof(palette[0])];
        memcpy(expected_map, pal_map, sizeof(pal_map));
        memcpy(expected_palette, palette, sizeof(palette));
        const DrawState_t expected = drawstate;
        engine_boot_look();
        pal_map[1] = 7;
        drawstate.transparency[3] = PALT_BIT;
        // one number resets that palette, here the secondary one, which the raw entry (two or more) never sees
        if (n == 0) p8_pal_reset();
        else if (n == 1) secondary_palette_reset();
        else p8_pal_raw(args[0].num.bits, raw_arg("p8_pal_raw", args, n, 1), raw_arg("p8_pal_raw", args, n, 2));
        assert(memcmp(expected_map, pal_map, sizeof(pal_map)) == 0);
        assert(memcmp(expected_palette, palette, sizeof(palette)) == 0);
        assert(memcmp(&expected, &drawstate, sizeof(drawstate)) == 0);
    }
    // a nil or false palette alone resets, as pal() does, and with a color to map it to is color 0
    rt_value none[] = {RT_NIL_V, RT_FALSE_V};
    for (uint8_t i = 0; i < 2; i++) {
        engine_boot_look();
        pal_map[1] = 7;
        p8_pal(NULL, 0, &none[i], 1);
        assert(pal_map[1] == 1);
        rt_value mapped[] = {none[i], RT_INT(9)};
        p8_pal(NULL, 0, mapped, 2);
        assert(pal_map[0] == 9);
    }
    rt_value t = rt_table_new(0, 1);
    rt_rawset(t, RT_INT(2), RT_INT(5));
    rt_value table_args[] = {t, RT_NIL_V};
    p8_pal(NULL, 0, table_args, 2);
    assert(pal_map[2] == 5);
    rt_release(&t);
}

static void compare_sounds(void) {
    const Sound idle = sound;
    // silent sfx never start; at volume 5 every note is heard, so each sfx holds the channel it gets
    for (uint8_t n = 0; n < 64; n++) {
        for (uint8_t note = 0; note < NOTES_PER_SFX; note++) {
            sound_mem[SFX_START + n * SFX_SIZE + note * 2 + 1] = 5 << 1;
        }
    }
    // with channel 0 busy, an sfx left to pick its channel plays somewhere else
    p8_sfx_raw(RT_INT(5).num.bits, 0, 0, 0);
    assert(sound.voices[0].owner == VOICE_SFX);
    const Sound initial = sound;
    for (int16_t id = -2; id <= 1; id++) {
        rt_value args[] = {RT_INT(id), RT_INT(0), RT_INT(0), RT_INT(2)};
        for (uint16_t n = 0; n <= 4; n++) {
            sound = initial;
            p8_sfx(NULL, 0, args, n);
            const Sound expected = sound;
            sound = initial;
            p8_sfx_args(args, n);
            assert(memcmp(&expected, &sound, sizeof(sound)) == 0);
            // sfx() does nothing, which only the generic entry sees
            if (n == 0) {
                assert(memcmp(&initial, &sound, sizeof(sound)) == 0);
                continue;
            }
            sound = initial;
            p8_sfx_raw(raw_arg("p8_sfx_raw", args, n, 0), raw_arg("p8_sfx_raw", args, n, 1),
                       raw_arg("p8_sfx_raw", args, n, 2), raw_arg("p8_sfx_raw", args, n, 3));
            assert(memcmp(&expected, &sound, sizeof(sound)) == 0);
        }
    }
    // a negative length plays to the end, as 0 does
    rt_value whole[] = {RT_INT(1), RT_INT(1), RT_INT(3), RT_INT(0)};
    sound = initial;
    p8_sfx(NULL, 0, whole, 4);
    const Sound to_the_end = sound;
    for (int16_t length = -1; length >= -2; length--) {
        whole[3] = RT_INT(length);
        sound = initial;
        p8_sfx(NULL, 0, whole, 4);
        assert(sound.voices[1].owner == VOICE_SFX && sound.voices[1].notes_left == 0);
        assert(memcmp(&to_the_end, &sound, sizeof(sound)) == 0);
    }
    // a channel the call doesn't pass is any free one, and nil is channel 0, busy as it is
    rt_value picked[] = {RT_INT(1), RT_NIL_V};
    sound = initial;
    p8_sfx(NULL, 0, picked, 1);
    assert(sound.voices[0].owner == VOICE_SFX && sound.voices[1].owner == VOICE_SFX);
    sound = initial;
    p8_sfx(NULL, 0, picked, 2);
    assert(sound.voices[0].track.sfx == 1 && sound.voices[1].owner != VOICE_SFX);
    sound = idle;
}

static void check_graphics_storage(void) {
    assert((void*)&graphics.game == (void*)&graphics.label);
    assert(font_image.pixels == artifacts_font_lua);
    assert(hud_image.pixels == artifacts_hud_p8);
    for (uint16_t c=0;c<256;c++) {
        uint16_t cell=(c/16)*8*128+(c%16)*8;
        for (uint8_t row=0;row<6;row++) {
            for (uint8_t col=0;col<8;col++) {
                assert(((font_rows[c][row] >> col) & 1) == (font_image.pixels[cell+row*128+col] != 0));
            }
        }
    }
    memset(graphics.label.sprite_data, 0x0f, sizeof(graphics.label.sprite_data));
    memset(graphics.game.sprite_data, 0, sizeof(graphics.game.sprite_data));
    assert(memcmp(font_image.pixels, artifacts_font_lua, sizeof(artifacts_font_lua)) == 0);
    memset(hud_buffer, 0, sizeof(hud_buffer));
    _draw_hud_sprite(hud_image, 0, 1, 0, 0);
    for (uint16_t x=0; x<SCREEN_WIDTH*2; x++) assert(hud_buffer[7*SCREEN_WIDTH*2+x] == 0);
    uint8_t solid[128*8];
    memset(solid, 1, sizeof(solid));
    _draw_hud_sprite((SpriteRows){solid,8}, 0, 0, SCREEN_WIDTH*2-2, HUD_HEIGHT-1);
}

// one lit screen pixel, and every shown pixel it appears at under each screen mode
static void compare_screen_modes(void) {
    static const struct {
        uint8_t mode;
        uint8_t count;
        uint8_t shown[4][2];
    } cases[] = {
        {0, 1, {{10, 20}}},
        {1, 2, {{20, 20}, {21, 20}}},
        {2, 2, {{10, 40}, {10, 41}}},
        {3, 4, {{20, 40}, {21, 40}, {20, 41}, {21, 41}}},
        {5, 2, {{10, 20}, {117, 20}}},
        {6, 2, {{10, 20}, {10, 107}}},
        {7, 4, {{10, 20}, {117, 20}, {10, 107}, {117, 107}}},
        {129, 1, {{117, 20}}},
        {130, 1, {{10, 107}}},
        {131, 1, {{117, 107}}},
        {133, 1, {{107, 10}}},
        {134, 1, {{117, 107}}},
        {135, 1, {{20, 117}}},
    };
    engine_reset_cart(MEMORY_CLEARED);
    gfx_cls(0);
    frontbuffer[20 * SCREEN_WIDTH / 2 + 10 / 2] = 9;
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        mem_write(0x5f2c, cases[c].mode);
        assert(mem_read(0x5f2c) == cases[c].mode);
        uint16_t lit = 0;
        const Presentation shown = presentation_now();
        for (uint8_t y = 0; y < SCREEN_HEIGHT; y++) {
            for (uint8_t x = 0; x < SCREEN_WIDTH; x++) {
                if (shown_pixel(frontbuffer, &shown, x, y) != 9) continue;
                bool expected = false;
                for (uint8_t i = 0; i < cases[c].count; i++) {
                    expected |= cases[c].shown[i][0] == x && cases[c].shown[i][1] == y;
                }
                assert(expected);
                lit++;
            }
        }
        assert(lit == cases[c].count);
    }
    // the console draws its own screens, like the pause menu, untransformed
    engine_boot_look();
    assert(mem_read(0x5f2c) == 0);
    engine_reset_cart(MEMORY_CLEARED);
}

// the frames, counted from the press, on which btnp is true while a button stays held
static uint32_t repeats_while_held(uint8_t rate, uint8_t delay, uint8_t interval, uint8_t frames) {
    engine_reset_cart(MEMORY_CLEARED);
    fps = rate;
    mem_write(0x5f5c, delay);
    mem_write(0x5f5d, interval);
    uint32_t fired = 0;
    for (uint8_t f = 0; f < frames; f++) {
        // as a backend does: the press only on its own frame
        memset(buttons_frame, 0, sizeof(buttons_frame));
        buttons[BTN_IDX_UP] = 1;
        buttons_frame[BTN_IDX_UP] = f == 0;
        buttons_repeat();
        if (buttons_frame[BTN_IDX_UP]) fired |= 1u << f;
    }
    buttons[BTN_IDX_UP] = 0;
    buttons_repeat();
    fps = 30;
    return fired;
}

static void compare_btnp_repeat(void) {
    assert(repeats_while_held(30, 0, 0, 28) == (1u << 0 | 1u << 15 | 1u << 19 | 1u << 23 | 1u << 27));
    assert(repeats_while_held(30, 255, 0, 31) == 1u << 0);
    assert(repeats_while_held(30, 2, 1, 6) == 0x3d);
    // pico-8 counts the delays in 30fps frames, two of a 60fps cart's
    assert(repeats_while_held(60, 0, 0, 32) == (1u << 0 | 1u << 30));
    assert(repeats_while_held(60, 2, 2, 12) == (1u << 0 | 1u << 4 | 1u << 8));
    engine_reset_cart(MEMORY_CLEARED);
}

// the updates, counted from the press, on which btnp is true while a button stays held and the cart calls
// _update_buttons() a number of times after each frame's own update
static uint64_t repeats_with_updates(uint8_t rate, uint8_t calls, uint8_t frames) {
    engine_reset_cart(MEMORY_CLEARED);
    fps = rate;
    uint64_t fired = 0;
    uint8_t update = 0;
    for (uint8_t f = 0; f < frames; f++) {
        hardware.held[BTN_IDX_UP] = true;
        input_poll();
        for (uint8_t c = 0; c <= calls; c++) {
            if (c > 0) p8__update_buttons(NULL, 0, NULL, 0);
            assert(p8_btn_raw(RT_INT(BTN_IDX_UP).num.bits, 0));
            if (p8_btnp_raw(RT_INT(BTN_IDX_UP).num.bits, 0)) fired |= 1ull << update;
            update++;
        }
    }
    hardware = (InputRead){0};
    input_poll();
    fps = 30;
    return fired;
}

// as pico-8 0.2.7 does it, read from carts held under a key press
static void compare_update_buttons(void) {
    assert(repeats_with_updates(30, 0, 20) == (1ull << 0 | 1ull << 15 | 1ull << 19));
    assert(repeats_with_updates(30, 2, 10) == (1ull << 0 | 1ull << 15 | 1ull << 19 | 1ull << 23 | 1ull << 27));
    assert(repeats_with_updates(30, 1, 20) == (1ull << 0 | 1ull << 15 | 1ull << 19 | 1ull << 23 | 1ull << 27 |
                                               1ull << 31 | 1ull << 35 | 1ull << 39));
    // a 60fps frame is half of one of btnp's
    assert(repeats_with_updates(60, 1, 25) == (1ull << 0 | 1ull << 30 | 1ull << 38 | 1ull << 46));
    // what the cart poked goes back to the buttons held, and a press it pokes isn't one
    engine_reset_cart(MEMORY_CLEARED);
    hardware.held[BTN_IDX_RIGHT] = true;
    input_poll();
    mem_write(0x5f4c, 0x11);
    mem_write(0x5f4d, 0x5);
    assert(p8_btn_mask() == RT_INT(0x511).num.bits);
    rt_value results[2] = {RT_INT(1), RT_INT(2)};
    p8__update_buttons(results, 2, NULL, 0);
    assert(results[0].tag == RT_NIL && results[1].tag == RT_NIL);
    assert(p8_btn_mask() == RT_INT(2).num.bits && p8_btnp_mask() == 0);
    assert(mem_read(0x5f4c) == 2 && mem_read(0x5f4d) == 0);
    hardware = (InputRead){0};
    input_poll();
    engine_reset_cart(MEMORY_CLEARED);
}

// A press is the hardware's alone, as pico-8 0.2.7 has it under real key presses: what a cart pokes at 0x5f4c lasts
// until the next frame's read and neither makes nor hides one, for the first player or any other.
static void compare_poked_buttons(void) {
    engine_reset_cart(MEMORY_CLEARED);
    fps = 30;
    hardware = (InputRead){0};
    input_poll();
    // a held button poked off goes on being held, its repeats where they were, and a button poked on isn't pressed
    uint32_t fired = 0;
    hardware.held[BTN_IDX_RIGHT] = true;
    for (uint8_t f = 0; f < 28; f++) {
        input_poll();
        assert(p8_btn_mask() == RT_INT(2).num.bits);
        if (p8_btnp_raw(RT_INT(BTN_IDX_RIGHT).num.bits, 0)) fired |= 1u << f;
        assert(!p8_btnp_raw(RT_INT(BTN_IDX_A).num.bits, 0));
        if (f == 6) mem_write(0x5f4c, 0);
        if (f == 24) mem_write(0x5f4c, 0x12);
    }
    assert(fired == (1u << 0 | 1u << 15 | 1u << 19 | 1u << 23 | 1u << 27));
    // a button kept poked on is pressed when it goes down, and only the hardware's are held at each frame
    hardware = (InputRead){0};
    input_poll();
    mem_write(0x5f4c, 0x12);
    input_poll();
    assert(p8_btn_mask() == 0 && p8_btnp_mask() == 0);
    mem_write(0x5f4c, 0x12);
    hardware.held[BTN_IDX_RIGHT] = true;
    input_poll();
    assert(p8_btn_mask() == RT_INT(2).num.bits && p8_btnp_mask() == RT_INT(2).num.bits);
    // the same within a frame, through _update_buttons()
    mem_write(0x5f4c, 0);
    p8__update_buttons(NULL, 0, NULL, 0);
    assert(p8_btn_mask() == RT_INT(2).num.bits && p8_btnp_mask() == 0);
    // the other players' poked buttons are never pressed, and are let go at the next frame
    mem_write(0x5f4d, 1);
    assert(p8_btn_raw(0, RT_INT(1).num.bits) && !p8_btnp_raw(0, RT_INT(1).num.bits));
    input_poll();
    assert(!p8_btn_raw(0, RT_INT(1).num.bits) && !p8_btnp_raw(0, RT_INT(1).num.bits));
    hardware = (InputRead){0};
    input_poll();
    engine_reset_cart(MEMORY_CLEARED);
}

// pico-8 0.2.7 under a held pause key, with 0x5f30 poked: btn(6) and btnp(6) only on the frame it goes down, and
// bit 6 in both masks and 0x5f4c then; an _update_buttons() within that frame keeps it held but not pressed
static void compare_pause_button(void) {
    engine_reset_cart(MEMORY_CLEARED);
    hardware = (InputRead){0};
    input_poll();
    hardware.held[BTN_IDX_PAUSE] = true;
    for (uint8_t f = 0; f < 20; f++) {
        mem_write(0x5f30, 1);
        input_poll();
        pause_menu_poll();
        const bool first = f == 0;
        assert(p8_btn_raw(RT_INT(BTN_IDX_PAUSE).num.bits, 0) == first);
        assert(p8_btnp_raw(RT_INT(BTN_IDX_PAUSE).num.bits, 0) == first);
        assert(p8_btn_mask() == RT_INT(first ? 64 : 0).num.bits && p8_btnp_mask() == p8_btn_mask());
        assert(mem_read(0x5f4c) == (first ? 64 : 0));
        if (!first) continue;
        p8__update_buttons(NULL, 0, NULL, 0);
        assert(p8_btn_raw(RT_INT(BTN_IDX_PAUSE).num.bits, 0));
        assert(!p8_btnp_raw(RT_INT(BTN_IDX_PAUSE).num.bits, 0));
    }
    hardware = (InputRead){0};
    input_poll();
    // a press the cart took clears 0x5f30, as pico-8 does, without opening the menu
    hardware.held[BTN_IDX_PAUSE] = true;
    mem_write(0x5f30, 1);
    input_poll();
    pause_menu_poll();
    assert(mem_read(0x5f30) == 0);
    hardware = (InputRead){0};
    input_poll();
    engine_reset_cart(MEMORY_CLEARED);
}

// select opens the pause menu over a cart that keeps taking pause, and closes it again; the cart sees none of it
static void check_system_menu(void) {
    engine_reset_cart(MEMORY_CLEARED);
    hardware = (InputRead){0};
    input_poll();
    const InputRead menu_frames[] = {{.system_menu = true}, {0}, {.system_menu = true}};
    scripted = menu_frames;
    scripted_left = sizeof(menu_frames) / sizeof(menu_frames[0]);
    mem_write(0x5f30, 1);
    hardware.system_menu = true;
    input_poll();
    assert(p8_btn_mask() == 0 && p8_btnp_mask() == 0);
    pause_menu_poll();
    // the menu ran its frames until select closed it
    assert(scripted_left == 0);
    assert(mem_read(0x5f30) == 1);
    // held on, it doesn't open again
    input_poll();
    pause_menu_poll();
    assert(p8_btn_mask() == 0 && p8_btnp_mask() == 0);
    hardware = (InputRead){0};
    input_poll();
    engine_reset_cart(MEMORY_CLEARED);
}

// offline, as pico-8 0.2.7 is under any arguments: nil and 0
static void compare_scoresub(void) {
    rt_value text = rt_str_new((const uint8_t*)"level", 5);
    rt_value args[] = {text, RT_INT(100), RT_TRUE_V};
    for (uint16_t n = 0; n <= 3; n++) {
        rt_value results[3] = {RT_INT(7), RT_INT(7), RT_INT(7)};
        p8_scoresub(results, 3, args, n);
        assert(results[0].tag == RT_NIL && results[1].tag == RT_NUM && results[1].num.bits == 0);
        assert(results[2].tag == RT_NIL);
        p8_scoresub(NULL, RT_MULTRET, args, n);
        rt_value inline_values[RT_EXPAND_INLINE];
        uint16_t count;
        rt_value* values = rt_expand_results(inline_values, 0, &count);
        assert(count == 2 && values[0].tag == RT_NIL && values[1].tag == RT_NUM && values[1].num.bits == 0);
        rt_expand_end(values, inline_values, 0, count);
    }
    rt_release(&text);
}

// the d-pad drives the devkit mouse while a cart has it on and has read the mouse, speeding up while held, and the
// cart's buttons don't see those presses; the pause menu still does. A cart that turns the devkit on and never
// reads the mouse, wanting only the keyboard, keeps its buttons.
static void compare_dpad_mouse(void) {
    engine_reset_cart(MEMORY_CLEARED);
    fps = 30;
    hardware = (InputRead){0};
    // offering no mouse, a cart that reads it gets nothing and keeps all its buttons
    mem_write(0x5f2d, 1);
    hardware.held[BTN_IDX_A] = true;
    input_poll();
    assert(mouse_read().x == 0 && mouse_read().buttons == 0 && buttons[BTN_IDX_A] == 1 && !presentation_now().pointer);
    hardware = (InputRead){0};
    engine_reset_cart(MEMORY_CLEARED);
    mouse_offer_set(MOUSE_DPAD_POINTER);
    assert(mouse_read().x == 0 && !presentation_now().pointer);
    mem_write(0x5f2d, 1);
    hardware.held[BTN_IDX_RIGHT] = true;
    hardware.held[BTN_IDX_A] = true;
    input_poll();
    assert(buttons[BTN_IDX_RIGHT] == 1 && buttons[BTN_IDX_A] == 1 && !presentation_now().pointer);
    hardware = (InputRead){0};
    input_poll();
    assert(mouse_read().x == 64 && mouse_read().y == 64 && presentation_now().pointer);
    uint8_t moved[3];
    for (uint8_t f = 0; f < 24; f++) {
        hardware.held[BTN_IDX_RIGHT] = true;
        input_poll();
        assert(buttons[BTN_IDX_RIGHT] == 0 && buttons_frame[BTN_IDX_RIGHT] == 0);
        if (f % 8 == 7) moved[f / 8] = mouse_read().x;
    }
    // a pixel a frame at first, then 2, 3 and 4 as the hold goes on
    assert(moved[0] == 73 && moved[1] == 90 && moved[2] == 115);
    hardware = (InputRead){0};
    hardware.held[BTN_IDX_A] = true;
    hardware.held[BTN_IDX_B] = true;
    input_poll();
    assert(mouse_read().buttons == 3 && buttons[BTN_IDX_A] == 0 && buttons_frame[BTN_IDX_B] == 0);
    input_owner_set(INPUT_CONSOLE);
    hardware = (InputRead){0};
    hardware.held[BTN_IDX_UP] = true;
    input_poll();
    assert(buttons[BTN_IDX_UP] == 1 && !presentation_now().pointer);
    input_owner_set(INPUT_CART);
    hardware = (InputRead){0};
    engine_reset_cart(MEMORY_CLEARED);
    assert(!presentation_now().pointer);
    // the next cart starts with the pointer in the middle, its buttons its own until it reads the mouse
    mem_write(0x5f2d, 1);
    assert(!presentation_now().pointer && mouse_read().x == 64 && presentation_now().pointer);
    engine_reset_cart(MEMORY_CLEARED);
    mouse_offer_set(MOUSE_NONE);
}

// clip's corners read back as poked, even past the screen, while drawing stays on it; crossed corners draw nothing
static void compare_clip_registers(void) {
    engine_reset_cart(MEMORY_CLEARED);
    gfx_cls(1);
    mem_write(0x5f22, 200);
    mem_write(0x5f23, 150);
    assert(mem_read(0x5f22) == 200 && mem_read(0x5f23) == 150);
    gfx_rectfill(0, 0, 127, 127, 7);
    assert(get_pixel(127, 127) == 7);
    mem_write(0x5f20, 20);
    mem_write(0x5f22, 10);
    gfx_rectfill(0, 0, 127, 127, 8);
    assert(get_pixel(15, 5) == 7 && mem_read(0x5f20) == 20 && mem_read(0x5f22) == 10);
    engine_reset_cart(MEMORY_CLEARED);
}

// the console's screens all read the buttons one way: X backs out of every one, pause and O open and pick
static void check_console_nav(void) {
    uint8_t pressed[BUTTON_COUNT] = {0};
    assert(nav_read(pressed) == NAV_NONE);
    pressed[BTN_IDX_A] = 1;
    assert(nav_read(pressed) == NAV_PICK);
    // going back wins over anything pressed with it
    pressed[BTN_IDX_B] = 1;
    assert(nav_read(pressed) == NAV_BACK);
    assert(nav_menu_move(0, 3, NAV_UP) == 2 && nav_menu_move(2, 3, NAV_DOWN) == 0 && nav_menu_move(1, 3, NAV_PICK) == 1);

    MenuItem items[MENU_ITEM_SLOTS] = {[1] = {.used = true}};
    MenuEntries main = menu_entries(items, false, PAGE_MAIN);
    uint8_t exit = menu_entry_index(&main, ENTRY_EXIT), item = 1;
    assert(main.entries[item].kind == ENTRY_ITEM);
    // X closes the menu from any entry, rather than picking it
    assert(menu_step(&main, PAGE_MAIN, exit, NAV_BACK).outcome == MENU_CONTINUE);
    assert(menu_step(&main, PAGE_MAIN, exit, NAV_PICK).outcome == MENU_EXIT);
    MenuStep step = menu_step(&main, PAGE_MAIN, item, NAV_PICK);
    assert(step.outcome == MENU_CALLBACK && step.slot == 1 && step.buttons == 1 << BTN_IDX_A);
    assert(step.close == CALLBACK_CLOSES_UNLESS_KEPT);
    step = menu_step(&main, PAGE_MAIN, item, NAV_LEFT);
    assert(step.buttons == 1 << BTN_IDX_LEFT && step.close == CALLBACK_STAYS_OPEN);
    assert(menu_step(&main, PAGE_MAIN, item, NAV_RIGHT).close == CALLBACK_STAYS_OPEN);
    assert(menu_step(&main, PAGE_MAIN, 0, NAV_UP).selected == main.count - 1);
    MenuEntries options = menu_entries(items, false, PAGE_OPTIONS);
    // on the options page X goes back to the main page, from a setting too
    assert(menu_step(&options, PAGE_OPTIONS, 0, NAV_BACK).outcome == MENU_MAIN);
    step = menu_step(&options, PAGE_OPTIONS, 0, NAV_RIGHT);
    assert(step.outcome == MENU_ADJUST && step.setting == SETTING_VOLUME && step.delta == 1);
    assert(menu_step(&options, PAGE_OPTIONS, 0, NAV_PICK).outcome == MENU_STAY);
}

// sizes read the same everywhere, six characters wide whatever they are, and never smaller than they are
static void check_size_text(void) {
    assert(strcmp(size_text(0).text, "  0 KB") == 0);
    assert(strcmp(size_text(1).text, "  1 KB") == 0);
    assert(strcmp(size_text(99 * 1024 + 1).text, "100 KB") == 0);
    assert(strcmp(size_text(999 * 1024).text, "999 KB") == 0);
    assert(strcmp(size_text(999 * 1024 + 1).text, "1.0 MB") == 0);
    assert(strcmp(size_text(0x2B0000).text, "2.7 MB") == 0);
    assert(strcmp(size_text(16 * 1024 * 1024).text, " 16 MB") == 0);
    assert(strcmp(size_text(UINT32_MAX).text, "4.0 GB") != 0 && strlen(size_text(UINT32_MAX).text) == 6);
}

// the map's bottom half is the sprite sheet's lower half, so mset, sset and poke there all see each other's writes
static void check_shared_map(void) {
    memset(graphics.game.sprite_data, 0, sizeof(graphics.game.sprite_data));
    rt_value out = RT_NIL_V;
    rt_value mset_args[] = {RT_INT(5), RT_INT(40), RT_INT(0xa7)};
    p8_mset(&out, 1, mset_args, 3);
    // cell (5, 40) is byte 0x1000 + 8 * 128 + 5, and a map row is two sheet rows: pixels 10 and 11 of row 80, the
    // left one in the low nibble
    rt_value sget_args[] = {RT_INT(10), RT_INT(80)};
    p8_sget(&out, 1, sget_args, 2);
    assert(out.num.bits == 0x7 << 16);
    sget_args[0] = RT_INT(11);
    p8_sget(&out, 1, sget_args, 2);
    assert(out.num.bits == 0xa << 16);
    rt_value sset_args[] = {RT_INT(10), RT_INT(80), RT_INT(3)};
    p8_sset(&out, 1, sset_args, 3);
    rt_value mget_args[] = {RT_INT(5), RT_INT(40)};
    p8_mget(&out, 1, mget_args, 2);
    assert(out.num.bits == 0xa3 << 16);
    rt_value peek_args[] = {RT_INT(0x1000 + 8 * 128 + 5)};
    p8_peek(&out, 1, peek_args, 1);
    assert(out.num.bits == 0xa3 << 16);
    rt_value poke_args[] = {RT_INT(0x1000 + 8 * 128 + 5), RT_INT(0x41)};
    p8_poke(&out, 1, poke_args, 2);
    p8_mget(&out, 1, mget_args, 2);
    assert(out.num.bits == 0x41 << 16);
    // the top half is the map's own
    rt_value top_args[] = {RT_INT(5), RT_INT(3), RT_INT(9)};
    p8_mset(&out, 1, top_args, 3);
    p8_mget(&out, 1, top_args, 2);
    assert(out.num.bits == 9 << 16);
    rt_value top_peek[] = {RT_INT(0x2000 + 3 * 128 + 5)};
    p8_peek(&out, 1, top_peek, 1);
    assert(out.num.bits == 9 << 16);
}

// load() hands the next cart all of memory but the draw state registers, as pico-8 does: a game split over carts
// passes its data, custom font and screen on that way; a cart started from the menu gets it cleared
static void check_memory_across_load(void) {
    static const uint16_t kept[] = {0x4300, 0x5600, 0x5dff, 0x5e00, 0x5f80, 0x5fff, 0x6000, 0x7fff, 0x8000, 0xffff};
    engine_reset_cart(MEMORY_CLEARED);
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) mem_write(kept[i], 0x23);
    mem_write(0x5f54, 0x80);
    mem_write(0x5f40, 3);
    engine_reset_cart(MEMORY_KEPT);
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) assert(mem_read(kept[i]) == 0x23);
    assert(mem_read(0x5f54) == 0 && mem_read(0x5f40) == 0);
    engine_reset_cart(MEMORY_CLEARED);
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) assert(mem_read(kept[i]) == 0);
}

// A title that loads its level through a bootstrap cart, as poom does: the bootstrap's start resets the screen
// palette before it loads the level, without presenting anything, so the badge over the title's frame shows that
// frame in the colors it was presented with, and only the badge in the console's own
static void check_loading_badge_colors(void) {
    engine_reset_cart(MEMORY_CLEARED);
    gfx_cls(3);
    mem_write(0x5f10, 0x81);
    mem_write(0x5f13, 0x8b);
    frame_present();
    assert(shown_frame[64 * SCREEN_WIDTH + 64] == secret_palette[11]);
    engine_reset_cart(MEMORY_KEPT);
    assert(mem_read(0x5f13) == 3);
    loading_badge_show();
    assert(shown_frame[64 * SCREEN_WIDTH + 64] == secret_palette[11]);
    assert(shown_frame[1 * SCREEN_WIDTH + 1] == original_palette[0]);
    engine_reset_cart(MEMORY_CLEARED);
}

// memcpy over overlapping ranges, either way round and across the wrap past 0xffff, gives memmove's result, longer
// than a chunk of the copy or not. The ranges stay in memory that reads back what was written: the screen, upper
// memory and, past the wrap, the sprite sheet and the map.
#define PLAIN_START 0x6000
#define PLAIN_LEN 0xd000
static void check_overlapping_copies(void) {
    engine_reset_cart(MEMORY_CLEARED);
    static uint8_t expected[PLAIN_LEN];
    for (uint32_t i = 0; i < PLAIN_LEN; i++) mem_write((uint16_t)(PLAIN_START + i), (uint8_t)rand());
    for (uint16_t round = 0; round < 400; round++) {
        uint16_t len = round % 4 == 0 ? rand() % 64 + 1 : rand() % 0x1800 + 1;
        uint32_t from = rand() % (PLAIN_LEN - len);
        int32_t shift = rand() % 2 ? rand() % (2 * len + 1) - len : rand() % 0x4000 - 0x2000;
        uint32_t to = (uint32_t)MIN(MAX((int32_t)from + shift, 0), (int32_t)(PLAIN_LEN - len));
        for (uint32_t i = 0; i < PLAIN_LEN; i++) expected[i] = mem_read((uint16_t)(PLAIN_START + i));
        memmove(&expected[to], &expected[from], len);
        rt_value args[] = {RT_INT((uint16_t)(PLAIN_START + to)), RT_INT((uint16_t)(PLAIN_START + from)), RT_INT(len)};
        p8_memcpy(NULL, 0, args, 3);
        for (uint32_t i = 0; i < PLAIN_LEN; i++) assert(mem_read((uint16_t)(PLAIN_START + i)) == expected[i]);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// What a write to the registers at 0x5e00-0x5fff leaves: memory as peek reads it and the engine's state made from it
typedef struct {
    uint8_t memory[0x200];
    DrawState_t draw;
    color_t shown[16];
    MapLayout map;
    const uint8_t* sprites;
    const uint8_t* screen;
    uint8_t draw_colors[16];
    rt_rng rng;
    bool buttons[BUTTON_COUNT];
} RegisterState;

static void register_state(RegisterState* state) {
    memset(state, 0, sizeof(*state));
    for (uint16_t i = 0; i < sizeof(state->memory); i++) state->memory[i] = mem_read(0x5e00 + i);
    state->draw = drawstate;
    memcpy(state->shown, palette, sizeof(state->shown));
    state->map = map_layout;
    state->sprites = gfx_window;
    state->screen = draw_target;
    memcpy(state->draw_colors, draw_colors(), sizeof(state->draw_colors));
    state->rng = rt_rng_state();
    memcpy(state->buttons, buttons, sizeof(state->buttons));
}

typedef enum { BLOCK_COPY, BLOCK_SET, BLOCK_POKE, BLOCK_POKE2, BLOCK_POKE4, BLOCK_POKE4_WORDS } BlockWrite;

typedef struct {
    BlockWrite kind;
    uint16_t dst;
    uint16_t src;
    uint16_t len;
    uint32_t values[16];
} RegisterBlock;

static uint8_t block_width(BlockWrite kind) {
    return kind == BLOCK_POKE2 ? 2 : kind == BLOCK_POKE4 || kind == BLOCK_POKE4_WORDS ? 4 : 1;
}

// the bytes the block writes, little-endian values for the pokes, read before any of them is written
static void block_bytes(const RegisterBlock* block, uint8_t* bytes) {
    uint8_t width = block_width(block->kind);
    for (uint16_t i = 0; i < block->len; i++) {
        switch (block->kind) {
            case BLOCK_COPY: bytes[i] = mem_read(block->src + i); break;
            case BLOCK_SET: bytes[i] = block->values[0]; break;
            default: bytes[i] = block->values[i / width] >> (8 * (i % width)); break;
        }
    }
}

static void block_write(const RegisterBlock* block) {
    if (block->kind == BLOCK_COPY) {
        rt_value copy[] = {RT_INT(block->dst), RT_INT(block->src), RT_INT(block->len)};
        p8_memcpy(NULL, 0, copy, 3);
        return;
    }
    if (block->kind == BLOCK_SET) {
        rt_value set[] = {RT_INT(block->dst), RT_INT(block->values[0]), RT_INT(block->len)};
        p8_memset(NULL, 0, set, 3);
        return;
    }
    uint8_t width = block_width(block->kind);
    uint16_t count = block->len / width;
    assert(count <= 16);
    if (block->kind == BLOCK_POKE4_WORDS) {
        p8_poke4_words(RT_INT(block->dst).num.bits, (const int32_t*)block->values, count);
        return;
    }
    rt_value args[17] = {RT_INT(block->dst)};
    for (uint16_t i = 0; i < count; i++) {
        args[1 + i] = width == 4 ? RT_NUM_BITS(block->values[i]) : RT_INT((int16_t)block->values[i]);
    }
    void (*poke)(rt_value*, uint8_t, const rt_value*, uint16_t) =
        width == 4 ? p8_poke4 : width == 2 ? p8_poke2 : p8_poke;
    poke(NULL, 0, args, 1 + count);
}

// memcpy, memset and the pokes into the registers, at any place and length, plain registers and ones the engine
// keeps in its own form or acts on alike, leave what as many single-byte pokes of the same bytes would
#define REGISTER_BLOCKS 600
static void check_register_blocks(void) {
    static RegisterBlock blocks[REGISTER_BLOCKS];
    static RegisterState after[REGISTER_BLOCKS];
    for (uint16_t n = 0; n < REGISTER_BLOCKS; n++) {
        RegisterBlock* block = &blocks[n];
        block->kind = rand() % 6;
        uint8_t width = block_width(block->kind);
        uint16_t most = block->kind == BLOCK_COPY || block->kind == BLOCK_SET ? 0x120 : 16 * width;
        block->dst = 0x5e00 + rand() % 0x200;
        block->len = MIN(rand() % most + 1, 0x6000 - block->dst) / width * width;
        if (block->len == 0) block->len = width, block->dst = 0x6000 - width;
        // from general RAM, which is copied from directly, or from the registers, overlapping the destination
        block->src = rand() % 2 ? 0x4300 + rand() % 0x1a00 : 0x5e00 + rand() % (0x200 - block->len + 1);
        for (uint8_t i = 0; i < 16; i++) block->values[i] = (uint32_t)rand() << 16 ^ (uint32_t)rand();
    }
    for (uint8_t pass = 0; pass < 2; pass++) {
        engine_reset_cart(MEMORY_CLEARED);
        // the generator's state and the held buttons outlast a cart's start
        rt_rng_state_set((rt_rng){.hi = 1, .lo = 2});
        memset(buttons, 0, sizeof(buttons));
        srand(7);
        for (uint16_t i = 0x4300; i < 0x5d00; i++) mem_write(i, rand());
        for (uint16_t n = 0; n < REGISTER_BLOCKS; n++) {
            if (pass == 0) {
                block_write(&blocks[n]);
                register_state(&after[n]);
                continue;
            }
            uint8_t bytes[0x200];
            block_bytes(&blocks[n], bytes);
            for (uint16_t i = 0; i < blocks[n].len; i++) mem_write(blocks[n].dst + i, bytes[i]);
            RegisterState state;
            register_state(&state);
            assert(memcmp(&state, &after[n], sizeof(state)) == 0);
        }
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// a palette copied in from RAM, as 3d carts do to shade each row, is made into the colors sprites draw with once
static void check_palette_copy(void) {
    engine_reset_cart(MEMORY_CLEARED);
    for (uint8_t c = 0; c < 16; c++) mem_write(0x4300 + c, 15 - c | (c == 3 ? 0x10 : 0));
    uint32_t changes = draw_colors_changes;
    rt_value args[] = {RT_INT(0x5f00), RT_INT(0x4300), RT_INT(16)};
    p8_memcpy(NULL, 0, args, 3);
    assert(draw_colors_changes == changes + 1);
    for (uint8_t c = 0; c < 16; c++) assert(mem_read(0x5f00 + c) == (15 - c | (c == 3 ? 0x10 : 0)));
    assert(draw_colors()[0] == 15 && draw_colors()[3] == SPRITE_TRANSPARENT);
    // tline's wrap and offset are plain registers, which poke4 sets in one store
    int32_t wrap = 0x0201 << 16 | 0x0403;
    p8_poke4_words(RT_INT(TLINE_WRAP).num.bits, &wrap, 1);
    assert(mem_read(TLINE_WRAP) == 0x03 && mem_read(TLINE_WRAP + 1) == 0x04 && mem_read(TLINE_OFFSET + 1) == 0x02);
    engine_reset_cart(MEMORY_CLEARED);
}

// memcpy and memset go through the sprite sheet's and the screen's windows as they are when they start, even after
// writing the registers that move them, while poke moves them for the values after, as pico-8 does
static void check_windows_during_blocks(void) {
    engine_reset_cart(MEMORY_CLEARED);
    memset(&upper_ram[0], 0x22, 0x200);
    rt_value fill[] = {RT_INT(0), RT_INT(0x11), RT_INT(0x200)};
    p8_memset(NULL, 0, fill, 3);
    rt_value places[] = {RT_INT(0), RT_INT(0x80), RT_INT(0xa0), RT_INT(0x20), RT_INT(0x80)};
    p8_poke(NULL, 0, places, 5);
    // 0x5f54 then moves the sheet's window to 0x8000 and 0x5f55 the screen to 0xa000, partway through the copy
    rt_value copy[] = {RT_INT(0x5f54), RT_INT(0), RT_INT(0x1b0)};
    p8_memcpy(NULL, 0, copy, 3);
    assert(mem_read(0x5f54) == 0x80 && mem_read(0x5f55) == 0xa0);
    assert(frontbuffer[0] == 0x11 && frontbuffer[0xff] == 0x11 && upper_ram[0xa000 - UPPER_RAM_START] == 0);
    engine_reset_cart(MEMORY_CLEARED);
    rt_value set[] = {RT_INT(0x5f55), RT_INT(0xa0), RT_INT(0xb0)};
    p8_memset(NULL, 0, set, 3);
    assert(mem_read(0x5f55) == 0xa0 && frontbuffer[0] == 0xa0 && upper_ram[0xa000 - UPPER_RAM_START] == 0);
    engine_reset_cart(MEMORY_CLEARED);
    rt_value pokes[0xb1] = {RT_INT(0x5f55), RT_INT(0xa0), RT_INT(0x20), RT_INT(0x80)};
    for (uint16_t i = 4; i < 0xb1; i++) pokes[i] = RT_INT(0x33);
    p8_poke(NULL, 0, pokes, 0xb1);
    assert(mem_read(0x5f55) == 0xa0 && frontbuffer[0] == 0 && upper_ram[0xa000 - UPPER_RAM_START] == 0x33);
    engine_reset_cart(MEMORY_CLEARED);
}

// what 3d carts lean on: print poking memory, the secondary palette and fill patterns on sprites, sprites read from
// upper memory, and tline wrapping within part of the map
static void check_sprite_tricks(void) {
    engine_reset_cart(MEMORY_CLEARED);
    // \^! pokes from a full 16-bit address: here the screen palette, with a secret color
    uint8_t sheet_byte = mem_read(0x0010);
    rt_value poke = rt_str_new((const uint8_t*)"\x06!5f10\x88", 7);
    p8_print_cursor(&poke, 1);
    rt_release(&poke);
    assert(mem_read(0x5f10) == 0x88 && mem_read(0x0010) == sheet_byte);
    // the secondary palette boots as each color and a darker shade; pal(c, v, 2) sets it and pal(2) resets it
    assert(mem_read(0x5f63) == 0x13);
    rt_value args[] = {RT_INT(3), RT_INT(0x87), RT_INT(2)};
    p8_pal(NULL, 0, args, 3);
    assert(mem_read(0x5f63) == 0x87);
    // a fill pattern applied to sprites draws a sprite's color 3 as its pair: 8 where the pattern is set, 7 where clear
    graphics.game.sprite_data[0] = 3;
    graphics.game.sprite_data[1] = 3;
    drawstate.fill_pattern = 0x8000;
    drawstate.fill_value = (int32_t)(0x8000u << 16 | 0x4000);
    render_many(&graphics.game, 0, 0, 0, -1, false, false, __ONE, __ONE);
    assert(get_pixel(0, 0) == 8 && get_pixel(1, 0) == 7);
    drawstate.fill_pattern = 0;
    drawstate.fill_value = 0;
    rt_value reset_secondary = RT_INT(2);
    p8_pal(NULL, 0, &reset_secondary, 1);
    assert(mem_read(0x5f63) == 0x13);
    // 0x5f54 reads sprites from upper memory, two pixels to a byte with the left one low
    mem_write(0x8000, 0x95);
    mem_write(0x5f54, 0x80);
    assert(_sget(0, 0) == 5 && _sget(1, 0) == 9);
    mem_write(0x5f54, 0x00);
    assert(_sget(0, 0) == 3);
    // tline wraps within 0x5f38's cells and then moves by 0x5f3a's: the position 1 cell in, wrapped by 1, offset 64
    graphics.game.sprite_data[8] = 12;
    mem_write(0x2000 + 64, 1);
    mem_write(0x5f38, 1);
    mem_write(0x5f3a, 64);
    tline(0, 0, 0, 0, (fix32_t){.bits = 0x10000}, __ZERO, (fix32_t){.bits = 0x2000}, __ZERO, map_layer(0));
    assert(get_pixel(0, 0) == 12);
    engine_reset_cart(MEMORY_CLEARED);
}

// map() and tline() choose tiles by their layer argument as pico-8 0.2.7 draws them: sprites 1-5 flagged 1, 4, 5, 2
// and 0 in a row of cells, then for each layer which of the five pico-8 drew
static void check_map_layers(void) {
    static const struct {
        int16_t layer;
        bool drawn[5];
    } cases[] = {
        {0x5, {true, true, true, false, false}},  {0x1, {true, false, true, false, false}},
        {0x2, {false, false, false, true, false}}, {0x7, {true, true, true, true, false}},
        {0x100, {false, false, false, false, false}}, {-1, {true, true, true, true, false}},
        {0x105, {true, true, true, false, false}}, {0, {true, true, true, true, true}},
    };
    static const uint8_t flags[5] = {0x1, 0x4, 0x5, 0x2, 0x0};
    engine_reset_cart(MEMORY_CLEARED);
    for (uint8_t i = 0; i < 5; i++) {
        uint8_t sprite = i + 1;
        for (uint8_t y = 0; y < 8; y++) {
            for (uint8_t x = 0; x < 8; x++) graphics.game.sprite_data[y * 128 + sprite * 8 + x] = 7;
        }
        graphics.game.flags[sprite] = flags[i];
        mem_write(0x2000 + i, sprite);
    }
    for (uint8_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        gfx_cls(0);
        map(0, 0, 0, 0, 5, 1, map_layer(cases[c].layer));
        for (uint8_t i = 0; i < 5; i++) assert((get_pixel(i * 8, 0) == 7) == cases[c].drawn[i]);
        gfx_cls(0);
        tline(0, 0, 39, 0, __ZERO, __ZERO, (fix32_t){.bits = 0x2000}, __ZERO, map_layer(cases[c].layer));
        for (uint8_t i = 0; i < 5; i++) assert((get_pixel(i * 8, 0) == 7) == cases[c].drawn[i]);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// a random draw palette and transparency, camera, clip and fill pattern, which the sprite tests draw under
static void random_draw_state(void) {
    for (uint8_t c = 0; c < 16; c++) mem_write(0x5f00 + c, rand() % 2 ? c | (c == 0 ? 0x10 : 0) : rand() % 0x20);
    drawstate.camera_x = rand() % 40 - 20;
    drawstate.camera_y = rand() % 40 - 20;
    drawstate.clip = (ClipBounds){rand() % 64, rand() % 64, 64 + rand() % 65, 64 + rand() % 65};
    bool patterned = rand() % 4 == 0;
    drawstate.fill_pattern = patterned ? rand() : 0;
    drawstate.fill_value = (int32_t)((uint32_t)drawstate.fill_pattern << 16 | (patterned ? FILL_SPRITES : 0));
    drawstate.fill_transparent = rand() % 2;
}

// the 8x8 sprite path draws exactly what the general one does at that size, flipped or not, from the sheet or upper
// memory
static void check_fast_sprites(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(11);
    for (uint16_t i = 0; i < 128 * 128; i++) graphics.game.sprite_data[i] = rand() % 16;
    for (uint32_t a = 0x8000; a < 0x10000; a++) mem_write(a, rand() % 256);
    palidx_t general[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 4000; trial++) {
        random_draw_state();
        mem_write(0x5f54, rand() % 4 == 0 ? 0x80 : 0x00);
        uint16_t sx = rand() % 121, sy = rand() % 121;
        int16_t x = rand() % 160 - 16, y = rand() % 160 - 16;
        memset(frontbuffer, rand() % 256, sizeof(frontbuffer));
        memcpy(general, frontbuffer, sizeof(frontbuffer));
        bool flip_x = rand() % 2, flip_y = rand() % 2;
        if (flip_x || flip_y) fast_render_flipped(&graphics.game, sx, sy, x, y, flip_x, flip_y);
        else _fast_render(&graphics.game, sx, sy, x, y);
        palidx_t fast[sizeof(frontbuffer)];
        memcpy(fast, frontbuffer, sizeof(frontbuffer));
        memcpy(frontbuffer, general, sizeof(frontbuffer));
        _render(&graphics.game, sx, sy, x, y, -1, flip_x, flip_y, __ONE, __ONE);
        assert(memcmp(fast, frontbuffer, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// a patterned span draws exactly what its pixels drawn one at a time do, with or without the secondary palette and
// a transparent pattern
static void check_patterned_spans(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(13);
    palidx_t spanned[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 4000; trial++) {
        random_draw_state();
        for (uint8_t c = 0; c < 16; c++) mem_write(0x5f60 + c, rand() % 256);
        drawstate.fill_pattern = rand();
        drawstate.fill_secondary = rand() % 16;
        drawstate.fill_value = (int32_t)((uint32_t)drawstate.fill_pattern << 16 | (rand() % 2 ? FILL_SECONDARY_GLOBALLY : 0));
        int16_t x0 = rand() % 200 - 36, x1 = rand() % 200 - 36, y = rand() % 160 - 16;
        palidx_t color = rand() % 16;
        memset(frontbuffer, rand() % 256, sizeof(frontbuffer));
        palidx_t before[sizeof(frontbuffer)];
        memcpy(before, frontbuffer, sizeof(frontbuffer));
        shape_span(x0, x1, y, color);
        memcpy(spanned, frontbuffer, sizeof(frontbuffer));
        memcpy(frontbuffer, before, sizeof(frontbuffer));
        for (int16_t x = x0; x <= x1; x++) shape_pixel(x, y, color);
        assert(memcmp(spanned, frontbuffer, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// a line without a pattern draws what it does through shape_pixel: here the secondary palette maps every color to
// itself, which sends the line down shape_pixel's path while drawing the same colors
static void check_plain_lines(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(17);
    palidx_t plain[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 4000; trial++) {
        random_draw_state();
        drawstate.fill_pattern = 0;
        drawstate.fill_value = 0;
        int16_t x0 = rand() % 300 - 86, y0 = rand() % 300 - 86, x1 = rand() % 300 - 86, y1 = rand() % 300 - 86;
        if (rand() % 4 == 0) x1 = x0;
        palidx_t color = rand() % 16;
        memset(frontbuffer, rand() % 256, sizeof(frontbuffer));
        palidx_t before[sizeof(frontbuffer)];
        memcpy(before, frontbuffer, sizeof(frontbuffer));
        gfx_line(x0, y0, x1, y1, color);
        memcpy(plain, frontbuffer, sizeof(frontbuffer));
        memcpy(frontbuffer, before, sizeof(frontbuffer));
        for (uint8_t c = 0; c < 16; c++) mem_write(0x5f60 + c, c);
        drawstate.fill_value = FILL_SECONDARY_GLOBALLY;
        gfx_line(x0, y0, x1, y1, color);
        assert(memcmp(plain, frontbuffer, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// render_stretched as it was, a source lookup and a plot for every pixel, which the one composing rows must draw the
// same as
static void stretched_reference(Spritesheet* s, int16_t sx, int16_t sy, int16_t sw, int16_t sh, int16_t dx, int16_t dy,
                                int16_t dw, int16_t dh, bool flip_x, bool flip_y) {
    if (dw < 0) { dx += dw; dw = -dw; flip_x = !flip_x; }
    if (dh < 0) { dy += dh; dh = -dh; flip_y = !flip_y; }
    if (sw <= 0 || sh <= 0 || dw == 0 || dh == 0 || sw > 128 || sh > 128) return;
    uint32_t step_x = ((uint32_t)sw << 16) / dw, step_y = ((uint32_t)sh << 16) / dh;
    const uint8_t* lut = draw_colors();
    const uint8_t* packed = sprite_source_packed(s);
    int16_t mirror_x = MAX(sx, 0) + MIN(sx + sw, 128) - 1, mirror_y = MAX(sy, 0) + MIN(sy + sh, 128) - 1;
    for (int16_t y = 0; y < dh; y++) {
        int16_t src_y = sy + stretched_source(y, step_y);
        for (int16_t x = 0; x < dw; x++) {
            int16_t src_x = sx + stretched_source(x, step_x);
            int16_t px = dx + x - drawstate.camera_x, py = dy + y - drawstate.camera_y;
            if (src_x < 0 || src_x >= 128 || src_y < 0 || src_y >= 128 || clipped(px, py)) continue;
            // a flip mirrors the part of the source on the sheet
            uint8_t c = lut[sheet_pixel(s->sprite_data, packed, flip_x ? mirror_x - src_x : src_x,
                                        flip_y ? mirror_y - src_y : src_y)];
            if (c != SPRITE_TRANSPARENT) sprite_plot(px, py, c);
        }
    }
}

static void check_stretched_rows(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(19);
    for (uint16_t i = 0; i < 128 * 128; i++) graphics.game.sprite_data[i] = rand() % 16;
    for (uint32_t a = 0x8000; a < 0x10000; a++) mem_write(a, rand() % 256);
    palidx_t composed[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 3000; trial++) {
        random_draw_state();
        mem_write(0x5f54, rand() % 4 == 0 ? 0x80 : 0x00);
        int16_t sx = rand() % 160 - 16, sy = rand() % 160 - 16, sw = rand() % 40 - 4, sh = rand() % 40 - 4;
        int16_t dx = rand() % 160 - 16, dy = rand() % 160 - 16, dw = rand() % 80 - 30, dh = rand() % 80 - 30;
        bool flip_x = rand() % 2, flip_y = rand() % 2;
        memset(frontbuffer, rand() % 256, sizeof(frontbuffer));
        palidx_t before[sizeof(frontbuffer)];
        memcpy(before, frontbuffer, sizeof(frontbuffer));
        render_stretched(&graphics.game, sx, sy, sw, sh, dx, dy, dw, dh, flip_x, flip_y);
        memcpy(composed, frontbuffer, sizeof(frontbuffer));
        memcpy(frontbuffer, before, sizeof(frontbuffer));
        stretched_reference(&graphics.game, sx, sy, sw, sh, dx, dy, dw, dh, flip_x, flip_y);
        assert(memcmp(composed, frontbuffer, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// a layer argument as carts pass them: mostly none, else one flag, several, or a number past a byte
static int16_t random_layer(void) {
    if (rand() % 4 != 0) return 0;
    return rand() % 2 ? 1 << (rand() % 8) : rand() % 0x200;
}

// whether pico-8 draws the sprite under the layer argument (check_map_layers has what pico-8 does)
static bool layer_reference(int16_t layer, uint8_t sprite) {
    return layer == 0 || (graphics.game.flags[sprite] & layer & 0xff) != 0;
}

// map() as it was, every cell asked for tested against the screen and drawn as a sprite by the general path, which the
// one visiting only the cells in the clip and drawing whole tile rows must draw the same as
static void map_reference(int16_t mapX, int16_t mapY, int16_t screenX, int16_t screenY, int16_t cellW, int16_t cellH,
                          int16_t layer) {
    for (int16_t cy = 0; cy < cellH; cy++) {
        int16_t y = mapY + cy, ty = screenY + cy * 8;
        if (y < 0 || y >= 64) continue;
        if (ty - drawstate.camera_y <= -8 || ty - drawstate.camera_y >= SCREEN_HEIGHT) continue;
        for (int16_t cx = 0; cx < cellW; cx++) {
            int16_t x = mapX + cx, tx = screenX + cx * 8;
            if (x < 0 || x >= 128) continue;
            if (tx - drawstate.camera_x <= -8 || tx - drawstate.camera_x >= SCREEN_WIDTH) continue;
            uint8_t sprite = map_cell(x, y);
            if (sprite == 0 || !layer_reference(layer, sprite)) continue;
            _render(&graphics.game, (sprite % 16) * 8, (sprite / 16) * 8, tx, ty, -1, false, false, __ONE, __ONE);
        }
    }
}

// map() against map_reference on the screen as it is
static void compare_map(int16_t mx, int16_t my, int16_t sx, int16_t sy, int16_t w, int16_t h, int16_t layers) {
    palidx_t before[sizeof(frontbuffer)], visited[sizeof(frontbuffer)];
    memcpy(before, frontbuffer, sizeof(frontbuffer));
    map(mx, my, sx, sy, w, h, map_layer(layers));
    memcpy(visited, frontbuffer, sizeof(frontbuffer));
    memcpy(frontbuffer, before, sizeof(frontbuffer));
    map_reference(mx, my, sx, sy, w, h, layers);
    assert(memcmp(visited, frontbuffer, sizeof(frontbuffer)) == 0);
}

static void check_map_cells(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(29);
    for (uint16_t i = 0; i < 128 * 128; i++) graphics.game.sprite_data[i] = rand() % 16;
    for (uint16_t cell = 0; cell < 128 * 32; cell++) mem_write(0x2000 + cell, rand() % 4 == 0 ? 0 : rand() % 256);
    for (uint16_t s = 0; s < 256; s++) graphics.game.flags[s] = rand() % 256;
    for (uint16_t trial = 0; trial < 2000; trial++) {
        random_draw_state();
        int16_t mx = rand() % 160 - 16, my = rand() % 80 - 8, sx = rand() % 300 - 150, sy = rand() % 300 - 150;
        int16_t w = rand() % 40 - 4, h = rand() % 40 - 4;
        int16_t layers = random_layer();
        mem_write(0x5f54, rand() % 8 == 0 ? 0x80 : 0x00);
        memset(frontbuffer, rand() % 256, sizeof(frontbuffer));
        compare_map(mx, my, sx, sy, w, h, layers);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// the colors map() draws whole tile rows with follow the draw palette and transparency, and the rows the sheet as it
// is, however either is changed between draws: across the whole screen, at even and odd x, with every color opaque
// as often as not
static void check_map_after_changes(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(31);
    for (uint16_t i = 0; i < 128 * 128; i++) graphics.game.sprite_data[i] = rand() % 16;
    for (uint16_t cell = 0; cell < 128 * 32; cell++) mem_write(0x2000 + cell, rand() % 256);
    for (uint32_t a = 0x8000; a < 0x10000; a++) mem_write(a, rand() % 256);
    for (uint16_t trial = 0; trial < 3000; trial++) {
        switch (rand() % 7) {
            case 0: {
                rt_value args[] = {RT_INT(rand() % 16), RT_INT(rand() % 16)};
                p8_pal(NULL, 0, args, 2);
                break;
            }
            case 1: {
                rt_value args[] = {RT_INT(rand() % 16), rand() % 2 ? RT_TRUE_V : RT_FALSE_V};
                p8_palt(NULL, 0, args, 2);
                break;
            }
            case 2: {
                rt_value bits[] = {RT_INT(rand() % 2 ? 0 : rand() & 0xffff)};
                p8_palt(NULL, 0, bits, 1);
                break;
            }
            case 3: {
                rt_value args[] = {RT_INT(rand() % 0x2000), RT_INT(rand() % 256)};
                p8_poke(NULL, 0, args, 2);
                break;
            }
            case 4: {
                // from upper memory or elsewhere in the sheet
                rt_value args[] = {RT_INT(rand() % 0x1f00), RT_INT(rand() % 2 ? 0x8000 + rand() % 0x7000 : rand() % 0x1f00),
                                   RT_INT(rand() % 256)};
                p8_memcpy(NULL, 0, args, 3);
                break;
            }
            case 5: {
                rt_value args[] = {RT_INT(rand() % 128), RT_INT(rand() % 128), RT_INT(rand() % 16)};
                p8_sset(NULL, 0, args, 3);
                break;
            }
            case 6: mem_write(0x5f00 + rand() % 16, rand() % 0x20); break;
        }
        drawstate.camera_x = rand() % 16 - 8;
        drawstate.camera_y = rand() % 16 - 8;
        memset(frontbuffer, rand() % 256, sizeof(frontbuffer));
        compare_map(rand() % 112, rand() % 48, rand() % 16 - 8, rand() % 16 - 8, 17, 17, 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// print_mask as it was, every pixel of the glyph's cell tested, which the unscaled one visiting lit pixels must draw
// the same as
static void print_mask_reference(const PrintState* ps, int16_t x, int16_t y, const uint8_t rows[8], int16_t w, int16_t h,
                                 int16_t dx, int16_t dy, uint8_t color) {
    bool outline = dx != 0 || dy != 0;
    for (int16_t py = 0; py < MIN(h, 8) * ps->scale_y; py++) {
        for (int16_t px = 0; px < MIN(w, 8) * ps->scale_x; px++) {
            if (!print_lit(ps, rows, w, h, px, py)) continue;
            if (outline && print_lit(ps, rows, w, h, px + dx, py + dy)) continue;
            guarded_put_pixel(x + px + dx, y + py + dy, color);
        }
    }
}

static void check_glyph_masks(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(31);
    palidx_t masked[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 4000; trial++) {
        random_draw_state();
        PrintState ps = {.scale_x = 1, .scale_y = 1, .invert = rand() % 3 == 0};
        uint8_t rows[8];
        for (uint8_t r = 0; r < 8; r++) rows[r] = rand() % 256;
        int16_t x = rand() % 150 - 10, y = rand() % 150 - 10, w = rand() % 12 - 1, h = rand() % 12 - 1;
        int16_t dx = rand() % 3 - 1, dy = rand() % 3 - 1;
        uint8_t color = rand() % 16;
        memset(frontbuffer, rand() % 256, sizeof(frontbuffer));
        palidx_t before[sizeof(frontbuffer)];
        memcpy(before, frontbuffer, sizeof(frontbuffer));
        print_mask(&ps, x, y, rows, w, h, dx, dy, color);
        memcpy(masked, frontbuffer, sizeof(frontbuffer));
        memcpy(frontbuffer, before, sizeof(frontbuffer));
        print_mask_reference(&ps, x, y, rows, w, h, dx, dy, color);
        assert(memcmp(masked, frontbuffer, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// a step of tline's map position: none, whole cells, fractions of a cell either way, or several cells a pixel
static fix32_t random_tline_step(void) {
    int32_t reach = rand() % 4 == 0 ? 0x40000 : 0x8000;
    switch (rand() % 6) {
    case 0: return (fix32_t){.bits = 0};
    case 1: return (fix32_t){.bits = (rand() % 5 - 2) * 0x10000};
    case 2: return (fix32_t){.bits = (rand() % 2 ? 1 : -1) * (0x10000 >> (rand() % 9))};
    case 3: return (fix32_t){.bits = rand() % 0x400000 - 0x200000};
    default: return (fix32_t){.bits = rand() % reach - reach / 2};
    }
}

// tline's row path draws exactly what the general line does: every direction, clip, wrap, offset, camera, draw
// palette, transparency and pattern, over random positions and steps, both ways along the row, onto any screen
static void check_tline_rows(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(7);
    for (uint16_t i = 0; i < 128 * 128; i++) graphics.game.sprite_data[i] = rand() % 16;
    for (uint16_t cell = 0; cell < 128 * 32; cell++) mem_write(0x2000 + cell, rand() % 4 == 0 ? 0 : rand() % 256);
    for (uint16_t s = 0; s < 256; s++) graphics.game.flags[s] = rand() % 256;
    palidx_t row_drawn[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 6000; trial++) {
        mem_write(0x5f38, rand() % 3 == 0 ? 0 : 1 << (rand() % 8));
        mem_write(0x5f39, rand() % 3 == 0 ? 0 : 1 << (rand() % 8));
        mem_write(0x5f3a, rand() % 64);
        mem_write(0x5f3b, rand() % 32);
        random_draw_state();
        drawstate.fill_value |= rand() % 2 ? FILL_SPRITES : 0;
        int16_t x0 = rand() % 200 - 36, x1 = rand() % 200 - 36, y = rand() % 160 - 16;
        fix32_t mx = {.bits = rand() - RAND_MAX / 2}, my = {.bits = rand() - RAND_MAX / 2};
        fix32_t mdx = random_tline_step(), mdy = random_tline_step();
        MapLayer layers = map_layer(random_layer());
        for (uint16_t i = 0; i < sizeof(frontbuffer); i++) frontbuffer[i] = rand() % 256;
        palidx_t background[sizeof(frontbuffer)];
        memcpy(background, frontbuffer, sizeof(frontbuffer));
        tline(x0, y, x1, y, mx, my, mdx, mdy, layers);
        memcpy(row_drawn, frontbuffer, sizeof(frontbuffer));
        memcpy(frontbuffer, background, sizeof(frontbuffer));
        TlineMap map = tline_map(layers);
        tline_line(x0 - drawstate.camera_x, y - drawstate.camera_y, x1 - drawstate.camera_x, y - drawstate.camera_y,
                   mx.bits, my.bits, mdx.bits, mdy.bits, &map);
        assert(memcmp(row_drawn, frontbuffer, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// tline's column path draws exactly what the general line does, as the row path's test checks for rows, onto the
// screen or upper memory when a cart moves drawing there
static void check_tline_columns(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(23);
    for (uint16_t i = 0; i < 128 * 128; i++) graphics.game.sprite_data[i] = rand() % 16;
    for (uint16_t cell = 0; cell < 128 * 32; cell++) mem_write(0x2000 + cell, rand() % 4 == 0 ? 0 : rand() % 256);
    for (uint16_t s = 0; s < 256; s++) graphics.game.flags[s] = rand() % 256;
    palidx_t column_drawn[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 6000; trial++) {
        mem_write(0x5f38, rand() % 3 == 0 ? 0 : 1 << (rand() % 8));
        mem_write(0x5f39, rand() % 3 == 0 ? 0 : 1 << (rand() % 8));
        mem_write(0x5f3a, rand() % 64);
        mem_write(0x5f3b, rand() % 32);
        random_draw_state();
        drawstate.fill_value |= rand() % 2 ? FILL_SPRITES : 0;
        mem_write(0x5f55, rand() % 4 == 0 ? 0x80 : 0x60);
        int16_t y0 = rand() % 200 - 36, y1 = rand() % 200 - 36, x = rand() % 160 - 16;
        fix32_t mx = {.bits = rand() - RAND_MAX / 2}, my = {.bits = rand() - RAND_MAX / 2};
        fix32_t mdx = random_tline_step(), mdy = random_tline_step();
        MapLayer layers = map_layer(random_layer());
        for (uint16_t i = 0; i < sizeof(frontbuffer); i++) draw_target[i] = rand() % 256;
        palidx_t background[sizeof(frontbuffer)];
        memcpy(background, draw_target, sizeof(frontbuffer));
        tline(x, y0, x, y1, mx, my, mdx, mdy, layers);
        memcpy(column_drawn, draw_target, sizeof(frontbuffer));
        memcpy(draw_target, background, sizeof(frontbuffer));
        TlineMap map = tline_map(layers);
        tline_line(x - drawstate.camera_x, y0 - drawstate.camera_y, x - drawstate.camera_x, y1 - drawstate.camera_y,
                   mx.bits, my.bits, mdx.bits, mdy.bits, &map);
        assert(memcmp(column_drawn, draw_target, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// tline_line as it was, a map lookup per pixel, which the one that keeps its cell must draw the same as
static void tline_line_reference(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint32_t mx, uint32_t my, uint32_t mdx,
                                 uint32_t mdy, const TlineMap* map, int16_t layer) {
    int16_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int16_t dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int16_t err = dx + dy;
    while (true) {
        int32_t px = (int32_t)((mx & map->wrap_x) + map->offset_x) >> 13;
        int32_t py = (int32_t)((my & map->wrap_y) + map->offset_y) >> 13;
        int32_t cx = px >> 3, cy = py >> 3;
        if (!clipped(x0, y0) && cx >= 0 && cx < 128 && cy >= 0 && cy < 64) {
            uint8_t sprite = map_cell(cx, cy);
            if (sprite != 0 && layer_reference(layer, sprite)) {
                uint8_t c = map->lut[graphics.game.sprite_data[((sprite / 16) * 8 + (py & 7)) * 128 + (sprite % 16) * 8 + (px & 7)]];
                if (c != SPRITE_TRANSPARENT) sprite_plot(x0, y0, c);
            }
        }
        if (x0 == x1 && y0 == y1) break;
        int16_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
        mx += mdx;
        my += mdy;
    }
}

// lines at any angle draw what the reference draws: any wrap, offset, layers, clip (slivers of the screen too),
// pattern and map step, from on and far off the screen
static void check_tline_lines(void) {
    engine_reset_cart(MEMORY_CLEARED);
    srand(9);
    for (uint16_t i = 0; i < 128 * 128; i++) graphics.game.sprite_data[i] = rand() % 16;
    for (uint16_t cell = 0; cell < 128 * 32; cell++) mem_write(0x2000 + cell, rand() % 4 == 0 ? 0 : rand() % 256);
    for (uint16_t s = 0; s < 256; s++) graphics.game.flags[s] = rand() % 256;
    palidx_t reference[sizeof(frontbuffer)];
    for (uint16_t trial = 0; trial < 20000; trial++) {
        mem_write(0x5f38, rand() % 3 == 0 ? 0 : 1 << (rand() % 8));
        mem_write(0x5f39, rand() % 3 == 0 ? 0 : 1 << (rand() % 8));
        mem_write(0x5f3a, rand() % 64);
        mem_write(0x5f3b, rand() % 32);
        drawstate.clip = (ClipBounds){rand() % 64, rand() % 64, 64 + rand() % 65, 64 + rand() % 65};
        // a sliver of the screen, as carts clip to draw a long line a piece at a time
        int16_t sliver = rand() % 129, width = 1 + rand() % 8;
        if (trial % 3 == 1) drawstate.clip = (ClipBounds){sliver, 0, MIN(sliver + width, 128), 128};
        if (trial % 3 == 2) drawstate.clip = (ClipBounds){0, sliver, 128, MIN(sliver + width, 128)};
        bool patterned = rand() % 2;
        drawstate.fill_pattern = patterned ? rand() : 0;
        drawstate.fill_value = (int32_t)((uint32_t)drawstate.fill_pattern << 16 | (patterned ? FILL_SPRITES : 0));
        drawstate.fill_transparent = rand() % 2;
        int16_t x0 = rand() % 600 - 236, x1 = rand() % 600 - 236, y0 = rand() % 600 - 236, y1 = rand() % 600 - 236;
        uint32_t mx = rand() - RAND_MAX / 2, my = rand() - RAND_MAX / 2;
        uint32_t mdx = rand() % 0x8000 - 0x4000, mdy = rand() % 0x8000 - 0x4000;
        int16_t layer = random_layer();
        TlineMap map = tline_map(map_layer(layer));
        gfx_cls(0);
        tline_line_reference(x0, y0, x1, y1, mx, my, mdx, mdy, &map, layer);
        memcpy(reference, frontbuffer, sizeof(frontbuffer));
        gfx_cls(0);
        tline_line(x0, y0, x1, y1, mx, my, mdx, mdy, &map);
        assert(memcmp(reference, frontbuffer, sizeof(frontbuffer)) == 0);
    }
    engine_reset_cart(MEMORY_CLEARED);
}

// frames of the given draw time against a 33 ms schedule, drawing as the main loop does: the draws skipped and the
// time the frames took
typedef struct {
    uint16_t skipped;
    uint32_t elapsed;
} Paced;

static Paced pace_frames(uint16_t frames, uint32_t draw_ms, uint32_t stall_at, uint32_t stall_ms) {
    uint32_t t = 1000, deadline = t;
    FramePace pace = FRAME_ON_TIME;
    DrawOutcome last = DRAW_RAN;
    Paced paced = {0};
    for (uint16_t f = 0; f < frames; f++) {
        DrawOutcome draw = pace == FRAME_BEHIND && last == DRAW_RAN ? DRAW_SKIPPED : DRAW_RAN;
        t += 1 + (draw == DRAW_RAN ? draw_ms : 0) + (f == stall_at ? stall_ms : 0);
        FrameSchedule s = frame_schedule(deadline, t, 33);
        deadline = s.deadline;
        pace = s.pace;
        if ((int32_t)(deadline - t) > 0) t = deadline;
        paced.skipped += draw == DRAW_SKIPPED;
        last = draw;
    }
    paced.elapsed = t - 1000;
    return paced;
}

static void check_frame_schedule(void) {
    // within budget: nothing skipped, a frame every period
    Paced fits = pace_frames(300, 20, UINT32_MAX, 0);
    assert(fits.skipped == 0 && fits.elapsed == 300 * 33);
    // a little over: an occasional skip keeps the updates on schedule
    Paced over = pace_frames(340, 34, UINT32_MAX, 0);
    assert(over.skipped > 0 && over.skipped < 340 / 10);
    assert(over.elapsed <= 340 * 33 + 2 * 33);
    // far over: every other draw, never two skipped in a row
    Paced far = pace_frames(300, 90, UINT32_MAX, 0);
    assert(far.skipped == 150);
    // a stall costs one skipped draw at most, not a run of them
    Paced stalled = pace_frames(300, 20, 100, 5000);
    assert(stalled.skipped <= 1);
}

// time() as pico-8 counts it: the frame of the top-level code, each flip() of a loop in it, then a 30th or 60th of
// a second for each pass of the main loop, whose flip()s from _update or _draw don't count
static void check_cart_clock(void) {
    rt_value t;
    cart_clock_start();
    assert(p8_time_value() == 0x0888);
    p8_flip(NULL, 0, NULL, 0);
    p8_flip(NULL, 0, NULL, 0);
    assert(p8_time_value() == 0x1999);
    cart_clock_main_loop_frame(30);
    p8_flip(NULL, 0, NULL, 0);
    assert(p8_time_value() == 0x2222);
    cart_clock_start();
    cart_clock_main_loop_frame(60);
    assert(p8_time_value() == 0x0ccc);
    p8_t(&t, 1, NULL, 0);
    assert(t.tag == RT_NUM && t.num.bits == 0x0ccc);
}

// the color table sprites and tline keep follows every way the draw palette and transparency change
static void check_draw_colors(void) {
    engine_reset_cart(MEMORY_CLEARED);
    assert(draw_colors()[0] == SPRITE_TRANSPARENT && draw_colors()[3] == 3);
    remap_color(3, 8, 0);
    assert(draw_colors()[3] == 8);
    // one argument is every color's bit, color 0 the highest
    rt_value bits[1] = {RT_INT(1 << (15 - 3))};
    p8_palt(NULL, 0, bits, 1);
    assert(draw_colors()[3] == SPRITE_TRANSPARENT && draw_colors()[0] == 0);
    rt_value color_on[2] = {RT_INT(3), RT_FALSE_V};
    p8_palt(NULL, 0, color_on, 2);
    assert(draw_colors()[3] == 8);
    mem_write(0x5f05, 0x12);
    assert(draw_colors()[5] == SPRITE_TRANSPARENT);
    mem_write(0x5f05, 0x02);
    assert(draw_colors()[5] == 2);
    reset_one_palette(0);
    assert(draw_colors()[3] == 3);
    remap_color(4, 9, 0);
    draw_state_reset();
    assert(draw_colors()[4] == 4 && draw_colors()[0] == SPRITE_TRANSPARENT);
    engine_reset_cart(MEMORY_CLEARED);
}

// camera, clip, cursor, pal and palt give what they replace, as pico-8's do; carts save and restore with them
static void check_previous_state_results(void) {
    engine_boot_look();
    rt_value out[4] = {0};
    rt_value camera_args[] = {RT_INT(-3), RT_INT(2)};
    p8_camera(NULL, 0, camera_args, 2);
    p8_camera(out, 2, NULL, 0);
    assert(out[0].num.i == -3 && out[1].num.i == 2);
    rt_value clip_args[] = {RT_INT(10), RT_INT(20), RT_INT(30), RT_INT(40)};
    p8_clip(NULL, 0, clip_args, 4);
    rt_value narrower[] = {RT_INT(0), RT_INT(0), RT_INT(20), RT_INT(30), RT_TRUE_V};
    p8_clip(out, 4, narrower, 5);
    assert(out[0].num.i == 10 && out[1].num.i == 20 && out[2].num.i == 30 && out[3].num.i == 40);
    p8_clip(out, 4, NULL, 0);
    assert(out[0].num.i == 10 && out[1].num.i == 20 && out[2].num.i == 10 && out[3].num.i == 10);
    rt_value cursor_args[] = {RT_INT(7), RT_INT(9), RT_INT(11)};
    p8_cursor(NULL, 0, cursor_args, 3);
    p8_cursor(out, 3, NULL, 0);
    assert(out[0].num.i == 7 && out[1].num.i == 9 && out[2].num.i == 11);
    rt_value remap[] = {RT_INT(3), RT_INT(12)};
    p8_pal(NULL, 0, remap, 2);
    assert(p8_pal_raw(RT_INT(3).num.bits, RT_INT(8).num.bits, 0) == RT_INT(12).num.bits);
    rt_value shown[] = {RT_INT(5), RT_INT(0x85), RT_INT(1)};
    p8_pal(out, 1, shown, 3);
    assert(out[0].num.i == 5);
    p8_pal(out, 1, shown, 3);
    assert(out[0].num.i == 0x85);
    rt_value transparent[] = {RT_INT(0), RT_FALSE_V};
    p8_palt(out, 1, transparent, 2);
    assert(out[0].tag == RT_BOOL && out[0].b);
    rt_value one_transparent[] = {RT_INT(1), RT_TRUE_V};
    p8_palt(NULL, 0, one_transparent, 2);
    rt_value mask = RT_INT(3);
    p8_palt(out, 1, &mask, 1);
    assert(out[0].num.i == 0x4000);
    p8_palt(out, 1, NULL, 0);
    assert(out[0].num.i == 3);
    // color 0 alone is bit 15, which pico-8 gives as the integer it makes of 16 bits
    p8_palt(out, 1, NULL, 0);
    assert(out[0].num.i == -32768);
    engine_boot_look();
}

// A draw palette entry's color 3 as pico-8 0.2.7 has it after each step, read back with peek, and whether spr draws
// the color then: any bit of the high nibble makes it transparent, and pal and palt keep only palt's.
static void compare_draw_palette_bits(void) {
    typedef enum { POKE, PAL, PALT_ON, PALT_OFF, PALT_MASK_ALL, PAL_RESET_DRAW } Step;
    static const struct {
        uint8_t poked;
        Step step;
        uint8_t entry;
        uint8_t pal_previous;
    } cases[] = {
        {0x83, POKE, 0x83, 0}, {0x23, POKE, 0x23, 0}, {0x13, POKE, 0x13, 0}, {0x03, POKE, 0x03, 0},
        {0x83, PAL, 0x05, 0x83}, {0x13, PAL, 0x15, 0x13}, {0x83, PALT_ON, 0x13, 0}, {0x83, PALT_OFF, 0x03, 0},
        {0x23, PALT_MASK_ALL, 0x13, 0}, {0x83, PAL_RESET_DRAW, 0x03, 0},
    };
    for (uint8_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        engine_boot_look();
        mem_write(0x5f03, cases[i].poked);
        rt_value out[1] = {RT_NIL_V};
        rt_value pal_args[] = {RT_INT(3), RT_INT(5)};
        rt_value palt_args[] = {RT_INT(3), cases[i].step == PALT_ON ? RT_TRUE_V : RT_FALSE_V};
        rt_value mask = RT_INT(-1);
        rt_value draw_palette = RT_INT(0);
        if (cases[i].step == PAL) p8_pal(out, 1, pal_args, 2);
        if (cases[i].step == PALT_ON || cases[i].step == PALT_OFF) p8_palt(NULL, 0, palt_args, 2);
        if (cases[i].step == PALT_MASK_ALL) p8_palt(NULL, 0, &mask, 1);
        if (cases[i].step == PAL_RESET_DRAW) p8_pal(NULL, 0, &draw_palette, 1);
        if (cases[i].step == PAL) assert(out[0].num.i == cases[i].pal_previous);
        assert(mem_read(0x5f03) == cases[i].entry);
        uint8_t lut[16];
        sprite_colors(lut, -1);
        assert((lut[3] == SPRITE_TRANSPARENT) == (cases[i].entry >= 0x10));
        assert(lut[0] == SPRITE_TRANSPARENT);
    }
    // palt's previous value and mask count palt's bit alone
    engine_boot_look();
    mem_write(0x5f03, 0x83);
    rt_value out[1];
    rt_value palt_args[] = {RT_INT(3), RT_FALSE_V};
    p8_palt(out, 1, palt_args, 2);
    assert(out[0].tag == RT_BOOL && !out[0].b);
    mem_write(0x5f03, 0x83);
    p8_palt(out, 1, NULL, 0);
    assert(out[0].num.i == -32768);
    engine_boot_look();
}

// what pico-8's sspr draws when it stretches or flips, read back from pico-8 with this sheet: the top row's colors
// are 0 to 15 and the left column's 0 to 9; '-' is a pixel left as it was
static void check_stretched_sprites(void) {
    engine_boot_look();
    memset(graphics.game.sprite_data, 0, sizeof(graphics.game.sprite_data));
    for (uint8_t i = 0; i < 16; i++) graphics.game.sprite_data[i] = i;
    for (uint8_t i = 0; i < 10; i++) graphics.game.sprite_data[i * 128] = i;
    rt_value opaque[] = {RT_INT(0), RT_FALSE_V};
    p8_palt(NULL, 0, opaque, 2);
    const struct {
        int16_t sx, sy, sw, sh, dx, dy, dw, dh;
        bool flip_x, flip_y;
        bool vertical;
        const char* drawn;
    } cases[] = {
        {0, 0, 7, 1, 2, 0, 15, 1, false, false, false, "--001122333445566--"},
        {0, 0, 4, 1, 2, 0, 10, 1, false, false, false, "--0001122233--"},
        {0, 0, 10, 1, 2, 0, 4, 1, false, false, false, "--1368--"},
        {0, 0, 8, 1, 2, 0, -8, 1, false, false, false, "10----"},
        {0, 0, 4, 1, 2, 0, 10, 1, true, false, false, "--3332211100--"},
        {0, 0, 10, 1, 2, 0, 4, 1, true, false, false, "--8631--"},
        {0, 0, 4, 1, 12, 0, -10, 1, true, false, false, "--0001122233--"},
        {4, 0, -4, 1, 2, 0, 10, 1, false, false, false, "--------------"},
        {124, 0, 8, 1, 2, 0, 8, 1, false, false, false, "--0000------"},
        {0, 0, 1, 8, 0, 0, 1, 2, false, false, true, "26--"},
        {0, 0, 1, 4, 2, 0, 1, 10, false, true, true, "3332211100--"},
    };
    for (uint8_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        gfx_cls(15);
        render_stretched(&graphics.game, cases[i].sx, cases[i].sy, cases[i].sw, cases[i].sh, cases[i].dx, cases[i].dy,
                         cases[i].dw, cases[i].dh, cases[i].flip_x, cases[i].flip_y);
        for (uint8_t k = 0; cases[i].drawn[k]; k++) {
            char want = cases[i].drawn[k];
            uint8_t got = cases[i].vertical ? get_pixel(cases[i].dx, k) : get_pixel(k, 0);
            assert(got == (want == '-' ? 15 : (uint8_t)strtol((char[]){want, 0}, NULL, 16)));
        }
    }
    memset(graphics.game.sprite_data, 0, sizeof(graphics.game.sprite_data));
    engine_boot_look();
}

// lines as pico-8 draws them where they pass halfway between pixels, and where they leave through the left edge:
// each case's pixel count and one pixel it has where Bresenham's would have another
static void check_line_pixels(void) {
    engine_boot_look();
    const struct {
        int16_t x0, y0, x1, y1;
        uint16_t count;
        int16_t x, y;
        bool lit;
    } cases[] = {
        {0, 0, 10, 3, 11, 5, 1, true},       {5, 10, 0, 0, 11, 1, 1, true},     {10, 100, 3, 130, 28, 7, 115, true},
        {100, 10, 130, 3, 28, 115, 6, true}, {20, 5, -20, 6, 21, 0, 5, true},   {10, 100, -5, 130, 21, 0, 121, false},
    };
    for (uint8_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        gfx_cls(0);
        gfx_line(cases[i].x0, cases[i].y0, cases[i].x1, cases[i].y1, 7);
        uint16_t count = 0;
        for (int16_t y = 0; y < SCREEN_HEIGHT; y++) {
            for (int16_t x = 0; x < SCREEN_WIDTH; x++) count += get_pixel(x, y) == 7;
        }
        assert(count == cases[i].count);
        assert((get_pixel(cases[i].x, cases[i].y) == 7) == cases[i].lit);
    }
    engine_boot_look();
}

// where pico-8's print puts a tab: at multiples of the tab width from x 0, whatever x the print began at
static void check_tab_stops(void) {
    engine_boot_look();
    const struct {
        const char* text;
        int16_t x, right;
    } cases[] = {{"\ta", -1, 4},    {"\ta", -31, 4},  {"\ta", -32, -12}, {"\ta", -60, -28}, {"\ta", 0, 20},
                 {"\ta", 15, 20},   {"\ta", 16, 36},  {"ab\tc", 3, 20},  {"\ta\tb", 1, 36},
                 {"\x06s3\tc", 2, 16}};
    for (uint8_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        rt_value args[] = {rt_str_new((const uint8_t*)cases[i].text, strlen(cases[i].text)), RT_INT(cases[i].x),
                           RT_INT(0), RT_INT(7)};
        assert(p8_print_at(args, 4) == RT_INT(cases[i].right).num.bits);
        rt_release(&args[0]);
    }
    engine_boot_look();
}

// a custom font's per-glyph adjustments, as pico-8 draws them: glyph a (width 6) is 2 narrower, b 1 wider and a
// pixel higher, and \^x's width is adjusted too
static void check_custom_font_adjustments(void) {
    engine_boot_look();
    for (uint16_t a = 0x5600; a < 0x5e00; a++) mem_write(a, 0);
    const uint8_t attributes[] = {6, 8, 7, 0, 0, 1};
    for (uint8_t i = 0; i < sizeof(attributes); i++) mem_write(0x5600 + i, attributes[i]);
    for (uint8_t row = 0; row < 8; row++) {
        mem_write(0x5600 + 'a' * 8 + row, 0xff);
        mem_write(0x5600 + 'b' * 8 + row, 0xff);
    }
    // 'a' - 16 is odd, so its nibble is the high one of the byte it shares with '`'; 'b' has the low one of the next
    mem_write(0x5608 + ('a' - 16) / 2, 0x6 << 4);
    mem_write(0x5608 + ('b' - 16) / 2, 0x9);
    const struct {
        const char* text;
        int32_t right;
        int16_t top, height, width;
    } cases[] = {{"\x0e" "a", 4, 10, 7, 4}, {"\x0e" "b", 7, 9, 7, 7}, {"\x0e" "\x06" "x3a", 1, 10, 7, 1}};
    for (uint8_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        gfx_cls(0);
        rt_value args[] = {rt_str_new((const uint8_t*)cases[i].text, strlen(cases[i].text)), RT_INT(0), RT_INT(10),
                           RT_INT(7)};
        int32_t right = p8_print_at(args, 4);
        assert(right == RT_INT(cases[i].right).num.bits);
        rt_release(&args[0]);
        for (int16_t y = 8; y < 20; y++) {
            for (int16_t x = 0; x < 10; x++) {
                bool lit = y >= cases[i].top && y < cases[i].top + cases[i].height && x < cases[i].width;
                assert(get_pixel(x, y) == (lit ? 7 : 0));
            }
        }
    }
    for (uint16_t a = 0x5600; a < 0x5e00; a++) mem_write(a, 0);
    engine_boot_look();
}

// a shape with no color argument keeps both of color()'s colors, so a fill pattern's set bits draw the secondary
static void check_shape_default_color_keeps_secondary(void) {
    engine_boot_look();
    gfx_cls(1);
    rt_value pattern = RT_INT(0x5a5a);
    p8_fillp(NULL, 0, &pattern, 1);
    rt_value color = RT_INT(0x3b);
    p8_color(NULL, 0, &color, 1);
    rt_value corners[] = {RT_INT(0), RT_INT(0), RT_INT(3), RT_INT(0)};
    p8_rectfill(NULL, 0, corners, 4);
    assert(get_pixel(0, 0) == 0xb && get_pixel(1, 0) == 3 && get_pixel(2, 0) == 0xb && get_pixel(3, 0) == 3);
    assert(mem_read(0x5f25) == 0x3b);
    engine_boot_look();
}

// The direct entries the compiler calls with numbers in place of the generic ones: called as the compiler calls them,
// with the defaults the list gives for arguments a call doesn't pass, each leaves the screen, memory and draw state
// as the generic entry given the same arguments does, and gives what it gives.
typedef rt_value (*RawEntry)(const rt_value* args, uint16_t n);
#define RAW(symbol, i) raw_arg(#symbol, args, n, i)
static rt_value raw_tline(const rt_value* args, uint16_t n) {
    p8_tline_raw(RAW(p8_tline_raw, 0), RAW(p8_tline_raw, 1), RAW(p8_tline_raw, 2), RAW(p8_tline_raw, 3),
                 RAW(p8_tline_raw, 4), RAW(p8_tline_raw, 5), RAW(p8_tline_raw, 6), RAW(p8_tline_raw, 7),
                 RAW(p8_tline_raw, 8));
    return RT_NIL_V;
}
static rt_value raw_rect(const rt_value* args, uint16_t n) {
    p8_rect_raw(RAW(p8_rect_raw, 0), RAW(p8_rect_raw, 1), RAW(p8_rect_raw, 2), RAW(p8_rect_raw, 3), RAW(p8_rect_raw, 4), n);
    return RT_NIL_V;
}
static rt_value raw_rectfill(const rt_value* args, uint16_t n) {
    p8_rectfill_raw(RAW(p8_rectfill_raw, 0), RAW(p8_rectfill_raw, 1), RAW(p8_rectfill_raw, 2), RAW(p8_rectfill_raw, 3),
                    RAW(p8_rectfill_raw, 4), n);
    return RT_NIL_V;
}
static rt_value raw_oval(const rt_value* args, uint16_t n) {
    p8_oval_raw(RAW(p8_oval_raw, 0), RAW(p8_oval_raw, 1), RAW(p8_oval_raw, 2), RAW(p8_oval_raw, 3), RAW(p8_oval_raw, 4), n);
    return RT_NIL_V;
}
static rt_value raw_ovalfill(const rt_value* args, uint16_t n) {
    p8_ovalfill_raw(RAW(p8_ovalfill_raw, 0), RAW(p8_ovalfill_raw, 1), RAW(p8_ovalfill_raw, 2), RAW(p8_ovalfill_raw, 3),
                    RAW(p8_ovalfill_raw, 4), n);
    return RT_NIL_V;
}
static rt_value raw_rrect(const rt_value* args, uint16_t n) {
    p8_rrect_raw(RAW(p8_rrect_raw, 0), RAW(p8_rrect_raw, 1), RAW(p8_rrect_raw, 2), RAW(p8_rrect_raw, 3),
                 RAW(p8_rrect_raw, 4), RAW(p8_rrect_raw, 5), n);
    return RT_NIL_V;
}
static rt_value raw_rrectfill(const rt_value* args, uint16_t n) {
    p8_rrectfill_raw(RAW(p8_rrectfill_raw, 0), RAW(p8_rrectfill_raw, 1), RAW(p8_rrectfill_raw, 2),
                     RAW(p8_rrectfill_raw, 3), RAW(p8_rrectfill_raw, 4), RAW(p8_rrectfill_raw, 5), n);
    return RT_NIL_V;
}
static rt_value raw_circ(const rt_value* args, uint16_t n) {
    p8_circ_raw(RAW(p8_circ_raw, 0), RAW(p8_circ_raw, 1), RAW(p8_circ_raw, 2), RAW(p8_circ_raw, 3), n);
    return RT_NIL_V;
}
static rt_value raw_circfill(const rt_value* args, uint16_t n) {
    p8_circfill_raw(RAW(p8_circfill_raw, 0), RAW(p8_circfill_raw, 1), RAW(p8_circfill_raw, 2), RAW(p8_circfill_raw, 3), n);
    return RT_NIL_V;
}
static rt_value raw_line(const rt_value* args, uint16_t n) {
    p8_line_raw(RAW(p8_line_raw, 0), RAW(p8_line_raw, 1), RAW(p8_line_raw, 2), RAW(p8_line_raw, 3), RAW(p8_line_raw, 4), n);
    return RT_NIL_V;
}
static rt_value raw_pset(const rt_value* args, uint16_t n) {
    p8_pset_raw(RAW(p8_pset_raw, 0), RAW(p8_pset_raw, 1), RAW(p8_pset_raw, 2), n);
    return RT_NIL_V;
}
static rt_value raw_pget(const rt_value* args, uint16_t n) {
    return RT_NUM_BITS(p8_pget_raw(RAW(p8_pget_raw, 0), RAW(p8_pget_raw, 1)));
}
static rt_value raw_sget(const rt_value* args, uint16_t n) {
    return RT_NUM_BITS(p8_sget_raw(RAW(p8_sget_raw, 0), RAW(p8_sget_raw, 1)));
}
static rt_value raw_sset(const rt_value* args, uint16_t n) {
    p8_sset_raw(RAW(p8_sset_raw, 0), RAW(p8_sset_raw, 1), RAW(p8_sset_raw, 2), n);
    return RT_NIL_V;
}
static rt_value raw_mget(const rt_value* args, uint16_t n) {
    return RT_NUM_BITS(p8_mget_raw(RAW(p8_mget_raw, 0), RAW(p8_mget_raw, 1)));
}
static rt_value raw_mset(const rt_value* args, uint16_t n) {
    p8_mset_raw(RAW(p8_mset_raw, 0), RAW(p8_mset_raw, 1), RAW(p8_mset_raw, 2));
    return RT_NIL_V;
}
static rt_value raw_fget(const rt_value* args, uint16_t n) {
    if (n == 1) return RT_NUM_BITS(p8_fget_flags(RAW(p8_fget_flags, 0)));
    return RT_BOOL_V(p8_fget_flag(RAW(p8_fget_flag, 0), RAW(p8_fget_flag, 1)));
}
static rt_value raw_sspr(const rt_value* args, uint16_t n) {
    p8_sspr_raw(RAW(p8_sspr_raw, 0), RAW(p8_sspr_raw, 1), RAW(p8_sspr_raw, 2), RAW(p8_sspr_raw, 3), RAW(p8_sspr_raw, 4),
                RAW(p8_sspr_raw, 5), RAW(p8_sspr_raw, 6), RAW(p8_sspr_raw, 7), n);
    return RT_NIL_V;
}
static rt_value raw_map(const rt_value* args, uint16_t n) {
    p8_map_raw(RAW(p8_map_raw, 0), RAW(p8_map_raw, 1), RAW(p8_map_raw, 2), RAW(p8_map_raw, 3), RAW(p8_map_raw, 4),
               RAW(p8_map_raw, 5), RAW(p8_map_raw, 6));
    return RT_NIL_V;
}
static rt_value raw_memcpy(const rt_value* args, uint16_t n) {
    p8_memcpy_raw(RAW(p8_memcpy_raw, 0), RAW(p8_memcpy_raw, 1), RAW(p8_memcpy_raw, 2));
    return RT_NIL_V;
}
static rt_value raw_memset(const rt_value* args, uint16_t n) {
    p8_memset_raw(RAW(p8_memset_raw, 0), RAW(p8_memset_raw, 1), RAW(p8_memset_raw, 2));
    return RT_NIL_V;
}
static rt_value raw_poke4(const rt_value* args, uint16_t n) {
    p8_poke4_values(args[0], args[1]);
    return RT_NIL_V;
}
#undef RAW

// everything a call can change: the screen, all of memory, and the draw state beside it
typedef struct {
    palidx_t screen[sizeof(frontbuffer)];
    uint8_t memory[0x10000];
    DrawState_t draw;
    uint8_t flags[sizeof(graphics.game.flags)];
} ConsoleState;

static void console_state(ConsoleState* state) {
    memcpy(state->screen, frontbuffer, sizeof(state->screen));
    for (uint32_t a = 0; a < 0x10000; a++) state->memory[a] = mem_read((uint16_t)a);
    state->draw = drawstate;
    memcpy(state->flags, graphics.game.flags, sizeof(state->flags));
}

// the state a call starts from: a camera, a pen with a secondary color, a line end to continue from or none, sprites,
// map cells and flags to read, and in the second round 0x5f34's fill pattern and inversion flags
static void raw_setup(uint8_t round) {
    engine_boot_look();
    gfx_cls(1);
    for (uint16_t i = 0; i < sizeof(graphics.game.sprite_data); i++) graphics.game.sprite_data[i] = 1 + i % 15;
    for (uint16_t i = 0; i < 256; i++) graphics.game.flags[i] = (uint8_t)(i * 37);
    for (uint16_t y = 0; y < 32; y++) for (uint16_t x = 0; x < 128; x++) map_cell_set(x, y, (uint8_t)(x * 3 + y));
    drawstate.camera_x = 3;
    drawstate.camera_y = -2;
    drawstate.pen_color = 9;
    drawstate.fill_secondary = 2;
    drawstate.line_x = 17;
    drawstate.line_y = 23;
    ram[LINE_END_UNSET_REGISTER - 0x4300] = round & 1;
    ram[FILL_FLAGS_REGISTER - 0x4300] = round & 2 ? 3 : 0;
}

static void compare_raw_entry(const char* name, void (*generic)(rt_value*, uint8_t, const rt_value*, uint16_t),
                              RawEntry raw, const rt_value* args, uint16_t fewest, uint16_t most) {
    static ConsoleState expected, got;
    for (uint8_t round = 0; round < 4; round++) {
        for (uint16_t n = fewest; n <= most; n++) {
            raw_setup(round);
            rt_value result = RT_NIL_V;
            generic(&result, 1, args, n);
            console_state(&expected);
            raw_setup(round);
            rt_value given = raw(args, n);
            console_state(&got);
            if (memcmp(&expected, &got, sizeof(expected)) != 0 || !rt_std_rawequal(result, given).b) {
                fprintf(stderr, "%s's direct entry differs with %u arguments in round %u\n", name, n, round);
                assert(false);
            }
        }
    }
}

static void compare_raw_entries(void) {
    // fractions, negatives, a color with a fill pattern's bit and inversion, a fill pattern's fraction
    const rt_value shapes[] = {RT_NUM_BITS(0x7c000), RT_NUM_BITS(-0x38000), RT_NUM_BITS(0x2d4000), RT_NUM_BITS(0x1e8000),
                               RT_NUM_BITS(0x188aa5a5), RT_NUM_BITS(0x1c000), RT_NUM_BITS(0x2000), RT_NUM_BITS(0x4000),
                               RT_INT(1)};
    const rt_value rounded[] = {RT_NUM_BITS(0x7c000), RT_NUM_BITS(0x38000), RT_INT(40), RT_NUM_BITS(0x1e8000), RT_INT(5),
                                RT_NUM_BITS(0x188aa5a5)};
    const rt_value circles[] = {RT_NUM_BITS(0x40c000), RT_NUM_BITS(0x2a8000), RT_NUM_BITS(0xb8000),
                                RT_NUM_BITS(0x100ca5a5)};
    const rt_value negative[] = {RT_INT(40), RT_INT(30), RT_NUM_BITS(-0x10000), RT_INT(7)};
    const rt_value tlines[] = {RT_NUM_BITS(-0x38000), RT_INT(20), RT_NUM_BITS(0x7f8000), RT_INT(90), RT_NUM_BITS(0x2c000),
                               RT_NUM_BITS(0x14000), RT_NUM_BITS(0x1800), RT_NUM_BITS(-0x400), RT_INT(1)};
    const rt_value pixels[] = {RT_NUM_BITS(0x2d8000), RT_NUM_BITS(0x14000), RT_NUM_BITS(0x1008c000)};
    const rt_value cells[] = {RT_NUM_BITS(0x5c000), RT_NUM_BITS(0xe8000), RT_NUM_BITS(0x2d8000)};
    const rt_value outside[] = {RT_INT(-1), RT_INT(300), RT_INT(4)};
    const rt_value sprite_flags[] = {RT_NUM_BITS(0x5c000), RT_NUM_BITS(0x38000)};
    const rt_value no_flags[] = {RT_INT(300), RT_INT(9)};
    const rt_value stretch[] = {RT_INT(3), RT_NUM_BITS(0x28000), RT_INT(9), RT_INT(5), RT_NUM_BITS(0x14c000), RT_INT(30),
                                RT_NUM_BITS(-0xe8000), RT_INT(11)};
    const rt_value maps[] = {RT_NUM_BITS(0x18000), RT_INT(2), RT_NUM_BITS(-0x3c000), RT_INT(7), RT_INT(9), RT_INT(4),
                             RT_INT(0)};
    const rt_value copies[] = {RT_NUM_BITS(0x60a08000), RT_NUM_BITS(0x60008000), RT_NUM_BITS(0x404000)};
    const rt_value fills[] = {RT_NUM_BITS(0x60a08000), RT_NUM_BITS(0x1238000), RT_NUM_BITS(0x404000)};
    compare_raw_entry("rect", p8_rect, raw_rect, shapes, 0, 5);
    compare_raw_entry("rectfill", p8_rectfill, raw_rectfill, shapes, 0, 5);
    compare_raw_entry("oval", p8_oval, raw_oval, shapes, 0, 5);
    compare_raw_entry("ovalfill", p8_ovalfill, raw_ovalfill, shapes, 0, 5);
    compare_raw_entry("rrect", p8_rrect, raw_rrect, rounded, 0, 6);
    compare_raw_entry("rrectfill", p8_rrectfill, raw_rrectfill, rounded, 0, 6);
    compare_raw_entry("circ", p8_circ, raw_circ, circles, 2, 4);
    compare_raw_entry("circfill", p8_circfill, raw_circfill, circles, 2, 4);
    compare_raw_entry("circfill", p8_circfill, raw_circfill, negative, 2, 4);
    compare_raw_entry("line", p8_line, raw_line, shapes, 0, 5);
    compare_raw_entry("tline", p8_tline, raw_tline, tlines, 2, 9);
    compare_raw_entry("pset", p8_pset, raw_pset, pixels, 2, 3);
    compare_raw_entry("pget", p8_pget, raw_pget, pixels, 0, 2);
    compare_raw_entry("pget", p8_pget, raw_pget, outside, 0, 2);
    compare_raw_entry("sget", p8_sget, raw_sget, cells, 0, 2);
    compare_raw_entry("sset", p8_sset, raw_sset, pixels, 0, 3);
    compare_raw_entry("mget", p8_mget, raw_mget, cells, 0, 2);
    compare_raw_entry("mget", p8_mget, raw_mget, outside, 0, 2);
    compare_raw_entry("mset", p8_mset, raw_mset, cells, 0, 3);
    compare_raw_entry("mset", p8_mset, raw_mset, outside, 0, 3);
    compare_raw_entry("fget", p8_fget, raw_fget, sprite_flags, 1, 2);
    compare_raw_entry("fget", p8_fget, raw_fget, no_flags, 1, 2);
    compare_raw_entry("sspr", p8_sspr, raw_sspr, stretch, 0, 8);
    compare_raw_entry("map", p8_map, raw_map, maps, 0, 7);
    compare_raw_entry("memcpy", p8_memcpy, raw_memcpy, copies, 0, 3);
    compare_raw_entry("memset", p8_memset, raw_memset, fills, 0, 3);
    // poke4's entry for values takes nil and what isn't a number as the generic one reads them
    rt_value word = rt_str_new((const uint8_t*)"0x12.5", 6);
    const rt_value pokes[][2] = {{RT_NUM_BITS(0x60108000), RT_NUM_BITS(0x12345678)}, {RT_INT(0x6020), RT_NIL_V},
                                 {RT_NIL_V, RT_INT(7)}, {RT_INT(0x6030), word}, {RT_INT(0x6040), RT_TRUE_V}};
    for (uint8_t i = 0; i < sizeof(pokes) / sizeof(pokes[0]); i++) {
        compare_raw_entry("poke4", p8_poke4, raw_poke4, pokes[i], 2, 2);
    }
    rt_release(&word);
}

static rt_value serial_call(int32_t channel_bits, uint16_t address, int32_t length_bits) {
    rt_value args[] = {RT_NUM_BITS(channel_bits), RT_INT(address), RT_NUM_BITS(length_bits)};
    rt_value result = RT_NIL_V;
    p8_serial(&result, 1, args, 3);
    return result;
}

static int16_t stat_int(int16_t n) {
    rt_value arg = RT_INT(n);
    rt_value result = RT_NIL_V;
    p8_stat(&result, 1, &arg, 1);
    assert(result.tag == RT_NUM);
    return result.num.i;
}

// serial(0x808)'s stream against what pico-8 0.2.7 plays (its SDL output recorded to a file): a sample v is
// (v - 128) * 256 for 4 output samples, added to the channels; filtered, each output sample is averaged with the
// one before
static void check_pcm_stream(void) {
    pcm_clear();
    sound_set_volume(SETTING_LEVEL_MAX);
    // what serial gives: the length in 1/8ths for the gpio pins, the delay and the stream, nothing elsewhere
    assert(serial_call(RT_INT(0x808).num.bits, 0x8000, 0x4ccc).num.bits == 0x4000);
    assert(serial_call(RT_INT(0xfe).num.bits, 0x8000, 0x28000).num.bits == 0x28000);
    assert(serial_call(RT_INT(0x101).num.bits, 0x8000, RT_INT(4).num.bits).num.i == 4);
    assert(serial_call(RT_INT(0x102).num.bits, 0x8000, RT_INT(4).num.bits).num.i == 0);
    assert(serial_call(RT_INT(0x805).num.bits, 0x8000, RT_INT(4).num.bits).num.i == 0);
    assert(serial_call(RT_INT(-1).num.bits, 0x8000, RT_INT(4).num.bits).num.i == 0);
    assert(serial_call(RT_INT(0x808).num.bits, 0x8000, RT_INT(-5).num.bits).num.i == 0);
    // a fraction of a byte queues nothing
    assert(stat_int(108) == 0);
    assert(stat_int(109) == 256 && stat_int(111) == 256);

    const uint8_t samples[] = {255, 0, 160, 128};
    for (uint8_t i = 0; i < sizeof(samples); i++) mem_write(0x8000 + i, samples[i]);
    ram[FEATURES_REGISTER - 0x4300] = FEATURE_PCM_UNFILTERED;
    assert(serial_call(RT_INT(0x808).num.bits, 0x8000, RT_INT(4).num.bits + 0x8000).num.bits == RT_INT(4).num.bits + 0x8000);
    assert(stat_int(108) == 4);
    int16_t out[20];
    fill_buffer(out, 6);
    // a sample still playing is still queued
    assert(stat_int(108) == 3);
    fill_buffer(out + 6, 14);
    assert(stat_int(108) == 0);
    for (uint8_t i = 0; i < 4; i++) {
        assert(out[i] == 32512 && out[4 + i] == INT16_MIN && out[8 + i] == 8192 && out[12 + i] == 0 && out[16 + i] == 0);
    }

    ram[FEATURES_REGISTER - 0x4300] = 0;
    serial_call(RT_INT(0x808).num.bits, 0x8000, RT_INT(3).num.bits);
    fill_buffer(out, 14);
    const int16_t filtered[14] = {16256, 32512, 32512, 32512, -128, INT16_MIN, INT16_MIN, INT16_MIN,
                                  -12288, 8192, 8192, 8192, 4096, 0};
    assert(memcmp(out, filtered, sizeof(filtered)) == 0);

    // 0x5f2f at 1 holds what plays where it is, silent, and so does the pause menu unless it's 2
    serial_call(RT_INT(0x808).num.bits, 0x8000, RT_INT(4).num.bits);
    for (uint8_t i = 0; i < 3; i++) {
        const uint8_t hold[] = {1, 0, 0};
        const PauseMenuState menu[] = {PAUSE_MENU_CLOSED, PAUSE_MENU_OPEN, PAUSE_MENU_OPEN};
        ram[0x5f2f - 0x4300] = hold[i];
        sound_pause_menu_set(menu[i]);
        fill_buffer(out, 8);
        for (uint8_t j = 0; j < 8; j++) assert(out[j] == 0);
        assert(stat_int(108) == 4);
    }
    ram[0x5f2f - 0x4300] = 2;
    fill_buffer(out, 8);
    assert(out[0] != 0 && stat_int(108) == 2);
    ram[0x5f2f - 0x4300] = 0;
    sound_pause_menu_set(PAUSE_MENU_CLOSED);
    fill_buffer(out, 8);
    assert(stat_int(108) == 0);

    // the positions wrap at 16 bits, as pico-8's count does
    serial_call(RT_INT(0x808).num.bits, 0x8000, RT_INT(0x7fff).num.bits);
    serial_call(RT_INT(0x808).num.bits, 0x8000, RT_INT(0x7fff).num.bits);
    assert(stat_int(108) == -2);
    // a cart starting again starts with nothing queued
    engine_reset_cart(MEMORY_CLEARED);
    assert(stat_int(108) == 0);
}

int main(void) {
    engine_init();
    // the runtime's strings and closures start with a cart's, here those of a cart that has none
    rt_register_cart_strs("", (const uint16_t[]){0}, 0, NULL);
    rt_register_closures(RT_RUNTIME_CLOSURES);
    check_draw_colors();
    check_cart_clock();
    check_previous_state_results();
    check_custom_font_adjustments();
    check_tab_stops();
    check_stretched_sprites();
    check_line_pixels();
    check_shape_default_color_keeps_secondary();
    check_frame_schedule();
    check_fast_sprites();
    check_patterned_spans();
    check_plain_lines();
    check_stretched_rows();
    check_map_cells();
    check_map_after_changes();
    check_glyph_masks();
    check_tline_rows();
    check_tline_columns();
    check_tline_lines();
    check_sprite_tricks();
    check_memory_across_load();
    check_overlapping_copies();
    check_register_blocks();
    check_palette_copy();
    check_windows_during_blocks();
    check_loading_badge_colors();
    check_console_nav();
    check_size_text();
    compare_clip_registers();
    compare_screen_modes();
    compare_btnp_repeat();
    compare_update_buttons();
    compare_poked_buttons();
    compare_pause_button();
    check_system_menu();
    compare_scoresub();
    compare_dpad_mouse();
    check_graphics_storage();
    check_shared_map();
    check_map_layers();
    compare_buttons();
    compare_sprites();
    compare_raw_entries();
    compare_palettes();
    compare_draw_palette_bits();
    compare_sounds();
    check_pcm_stream();
    rt_value text = rt_str_new((const uint8_t*)"hello", 5);
    rt_value table = rt_table_new(0, 0);
    rt_value values[] = {text, RT_INT(123), RT_TRUE_V, RT_NIL_V, table};
    for (uint8_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        for (uint16_t n = 1; n <= 5; n++) compare_print(values[i], n);
    }
    rt_release(&text);
    rt_release(&table);
    return 0;
}
