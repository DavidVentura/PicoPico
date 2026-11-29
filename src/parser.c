#include "data.h"

void mapParser(const uint8_t* line, int spriteLineCount, uint8_t* map_data) {
    const int offset = spriteLineCount * 128;
    uint8_t msn, lsn;
    for (uint8_t i = 0; i < 128; i++) {
        // lsb, gfx->map
        msn = line[i*2+1];
        lsn = line[i*2  ];
        uint8_t sprite = ((msn & 0xf) << 4) | (lsn & 0xf);
        map_data[i+offset] = sprite;
    }
}
