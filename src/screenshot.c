#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Screenshots for host backends; included after the engine, whose screen and palette it reads.

// PNG, uncompressed: stored deflate blocks need neither zlib nor a compressor

static uint32_t crc_table[256];

static uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    if (crc_table[1] == 0) {
        for (uint32_t n = 0; n < 256; n++) {
            uint32_t c = n;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[n] = c;
        }
    }
    for (size_t i = 0; i < len; i++) crc = crc_table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return crc;
}

static void put_be32(uint8_t* p, uint32_t v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void write_chunk(FILE* f, const char* type, const uint8_t* data, uint32_t len) {
    uint8_t head[8];
    put_be32(head, len);
    memcpy(head + 4, type, 4);
    fwrite(head, 1, 8, f);
    if (len > 0) fwrite(data, 1, len, f);
    uint32_t crc = crc32_update(0xffffffffu, head + 4, 4);
    if (len > 0) crc = crc32_update(crc, data, len);
    crc ^= 0xffffffffu;
    uint8_t tail[4];
    put_be32(tail, crc);
    fwrite(tail, 1, 4, f);
}

static void write_png(const char* path, const uint8_t* rgb, uint32_t w, uint32_t h) {
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        fprintf(stderr, "can't write %s: %s\n", path, strerror(errno));
        exit(1);
    }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ihdr[13] = {0};
    put_be32(ihdr, w);
    put_be32(ihdr + 4, h);
    ihdr[8] = 8;  // bits per channel
    ihdr[9] = 2;  // RGB
    write_chunk(f, "IHDR", ihdr, sizeof(ihdr));

    // each scanline starts with filter type 0
    size_t raw_len = (size_t)h * (1 + w * 3);
    uint8_t* raw = malloc(raw_len);
    for (uint32_t y = 0; y < h; y++) {
        raw[y * (1 + w * 3)] = 0;
        memcpy(&raw[y * (1 + w * 3) + 1], &rgb[y * w * 3], w * 3);
    }
    size_t blocks = (raw_len + 65534) / 65535;
    size_t z_len = 2 + raw_len + blocks * 5 + 4;
    uint8_t* z = malloc(z_len);
    size_t o = 0;
    z[o++] = 0x78;
    z[o++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_len; i += 65535) {
        uint16_t n = raw_len - i > 65535 ? 65535 : raw_len - i;
        z[o++] = i + n == raw_len;  // BFINAL on the last block, BTYPE 00 (stored)
        z[o++] = n & 0xff;
        z[o++] = n >> 8;
        z[o++] = ~n & 0xff;
        z[o++] = (uint16_t)~n >> 8;
        memcpy(&z[o], &raw[i], n);
        o += n;
        for (uint16_t k = 0; k < n; k++) {
            a = (a + raw[i + k]) % 65521;
            b = (b + a) % 65521;
        }
    }
    put_be32(&z[o], (b << 16) | a);
    o += 4;
    assert(o == z_len);
    write_chunk(f, "IDAT", z, z_len);
    write_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(z);
    free(raw);
}

// the screen as the player sees it, each pico-8 pixel scaled to s by s
static void save_screenshot(const char* path, uint32_t s) {
    uint32_t w = SCREEN_WIDTH * s, h = SCREEN_HEIGHT * s;
    uint8_t* rgb = malloc((size_t)w * h * 3);
    const Presentation shown = presentation_now();
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            color_t c = shown_color(frontbuffer, &shown, palette, x / s, y / s);
            uint8_t* px = &rgb[(y * w + x) * 3];
            // rgb565 widened, replicating the top bits so white stays white
            px[0] = ((c >> 11) << 3) | (c >> 13);
            px[1] = (((c >> 5) & 0x3f) << 2) | ((c >> 9) & 0x3);
            px[2] = ((c & 0x1f) << 3) | ((c >> 2) & 0x7);
        }
    }
    write_png(path, rgb, w, h);
    free(rgb);
}
