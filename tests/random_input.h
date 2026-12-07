#ifndef RANDOM_INPUT_H
#define RANDOM_INPUT_H
#include <stdbool.h>
#include <stdint.h>

// Deterministic input for unattended runs: random d-pad directions held, and X and O tapped regularly to
// start and restart games. Driven by input polls rather than frames, since carts may run their own flip()
// loops; play --random replays exactly what test_native_cart sees.
static uint32_t random_input_state = 12345;

static void random_input(uint32_t poll, bool held[BUTTON_COUNT]) {
    random_input_state = random_input_state * 1103515245 + 12345;
    uint8_t dpad = (random_input_state >> 16) % 5;  // 4 = no direction
    for (uint8_t i = 0; i < 4; i++) {
        held[i] = (dpad == i);
    }
    held[4] = (poll % 120) >= 60 && (poll % 120) < 62;
    held[5] = (poll % 90) < 2;
}

#endif
