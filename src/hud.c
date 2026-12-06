#include "data.h"
#include "backend.h"
#include "pico8api.h"
#include <string.h> //memset
#include <stdio.h>


// is 128*16*2 = 4KB
// Could be 64*8*2 = 1KB
uint8_t hud_buffer[SCREEN_WIDTH*HUD_HEIGHT*2];
// a game shows its frame rate; the launcher, which has none of its own, doesn't
typedef enum { HUD_RATE_SHOWN, HUD_RATE_HIDDEN } HudRate;


// position is an index, from the right
void _draw_hud_sprite(SpriteRows image, uint16_t sx, uint16_t sy, uint16_t xOffset, uint16_t yOffset) {
    if (yOffset >= HUD_HEIGHT || xOffset >= SCREEN_WIDTH * 2) return;
    uint16_t bottom = MIN(MIN((sy+1)*8, image.rows), sy*8 + HUD_HEIGHT - yOffset);
    uint16_t right = sx*8 + MIN(8, (SCREEN_WIDTH*2 - xOffset) / 2);
    for (uint16_t y=sy*8; y<bottom; y++) {
        for (uint16_t x=sx*8; x<right; x++) {
            uint8_t val = image.pixels[y*SCREEN_WIDTH + x];
            if (val > 0) {
                const color_t p = original_palette[val];
                uint16_t first_byte = (((y+yOffset)-(sy*8))*SCREEN_WIDTH*2+(x-(sx*8))*2 + xOffset);
                hud_buffer[first_byte  ] = (p >> 8);
                hud_buffer[first_byte+1] = p & 0xFF;
            }
        }
    }
}

// a glyph of the font in one colour, whatever colours the font image has
static void hud_glyph(uint8_t glyph, uint16_t xOffset, uint16_t yOffset, uint8_t colour) {
    const uint16_t sx = glyph % 16, sy = glyph / 16;
    const color_t p = original_palette[colour];
    for (uint16_t y = 0; y < 8 && y + yOffset < HUD_HEIGHT; y++) {
        for (uint16_t x = 0; x < 8 && xOffset + x * 2 + 1 < SCREEN_WIDTH * 2; x++) {
            if (font_image.pixels[(sy * 8 + y) * SCREEN_WIDTH + sx * 8 + x] == 0) continue;
            uint16_t first_byte = (y + yOffset) * SCREEN_WIDTH * 2 + x * 2 + xOffset;
            hud_buffer[first_byte] = p >> 8;
            hud_buffer[first_byte + 1] = p & 0xFF;
        }
    }
}

// the number's digits from xOffset, each glyph 4 pixels on; where the next glyph goes
static uint16_t hud_number(uint16_t n, uint16_t xOffset, uint8_t colour) {
    char digits[6];
    int len = snprintf(digits, sizeof(digits), "%u", n);
    for (int i = 0; i < len; i++, xOffset += 8) hud_glyph((uint8_t)digits[i], xOffset, 3, colour);
    return xOffset;
}

// the frames shown in the last second against the rate the cart asks for, green on it, orange a little under and red
// well under, so a cart one frame short of its rate is told apart from one on it
static void hud_frame_rate(void) {
    const uint16_t shown = shown_rate.rate > 0 ? shown_rate.rate : 0;
    if (fps <= 0 || fps > 1000) {
        hud_number(shown, 4, 7);
        return;
    }
    const uint8_t colour = shown + 1 >= fps ? 11 : shown * 4 >= fps * 3 ? 9 : 8;
    uint16_t x = hud_number(shown, 4, colour);
    hud_glyph('/', x, 3, 6);
    hud_number(fps, x + 8, 6);
}

void drawHud(HudRate rate) {
    memset(hud_buffer, 0x00, sizeof(hud_buffer));
    if (rate == HUD_RATE_SHOWN) hud_frame_rate();
    _draw_hud_sprite(hud_image, 3 - battery_left(), 0, 18*13, 0); // bat
    _draw_hud_sprite(hud_image, 3 - wifi_strength(), 1, 18*12, 0); // wifi

    uint8_t hour_fdigit, hour_ldigit, min_fdigit, min_ldigit;
    hour_fdigit = current_hour() / 10;
    hour_ldigit = current_hour() % 10;
    min_fdigit = current_minute() / 10;
    min_ldigit = current_minute() % 10;
    _draw_hud_sprite(font_image, hour_fdigit, 3, 110, 3);
    _draw_hud_sprite(font_image, hour_ldigit, 3, 118, 3);
    _draw_hud_sprite(font_image, 10, 3, 126, 3); // :, 6 wide, centered at 128 (which is 2x, so 64)
    _draw_hud_sprite(font_image, min_fdigit, 3, 134, 3);
    _draw_hud_sprite(font_image, min_ldigit, 3, 142, 3);
    draw_hud();
}
