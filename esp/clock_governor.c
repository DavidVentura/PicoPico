#ifndef CLOCK_GOVERNOR
#define CLOCK_GOVERNOR
#include <stdint.h>

// The CPU clock frames run at, as esp_pm's maximum: esp_pm runs both cores at the maximum while either is busy and
// drops to 80 MHz once both are idle, so the level sets how fast the game's work, the display's conversion and the
// sound's mixing go, and the waits between frames cost the least the hardware allows. On the ESP32 the speaker's
// I2S channel holds an APB lock for as long as it plays, and with a 240 MHz maximum esp_pm serves that lock at 240
// (240 comes from another PLL setting than 80 and 160): at CLOCK_240 the waits stay at 240 as well.
typedef enum { CLOCK_80, CLOCK_160, CLOCK_240, CLOCK_LEVELS } ClockLevel;
static const uint16_t CLOCK_MHZ[CLOCK_LEVELS] = {80, 160, 240};

// One gfx_flip to the next: the time the game's task spent sleeping in delay() and the rest, which is its work and
// its waits on the display, the sound's lock and preemption.
typedef struct {
    uint64_t busy_us;
    uint64_t slept_us;
} FrameSpan;

// A frame fits a level when its work would take at most this share of its span there, which leaves room for a
// frame heavier than the ones before it.
#define CLOCK_BUDGET_PERCENT 75
// the frames a lower level has to fit, and the frames a level is kept, before stepping down
#define CLOCK_WINDOW 16

typedef struct {
    ClockLevel level;
    // the lowest level each of the last frames fit, a ring that next points into
    ClockLevel needed[CLOCK_WINDOW];
    uint8_t next;
    // frames since the level changed, up to CLOCK_WINDOW
    uint8_t steady;
} Governor;

static ClockLevel clock_needed(FrameSpan span, ClockLevel ran_at) {
    // a frame that never slept ran past its period
    if (span.slept_us == 0) return CLOCK_240;
    // as if all of the work scaled with the clock; stalls on PSRAM and flash don't, so a lower level takes less than
    // this predicts, which adds to the margin rather than eating into it
    uint64_t cycles = span.busy_us * CLOCK_MHZ[ran_at];
    uint64_t budget_us = (span.busy_us + span.slept_us) * CLOCK_BUDGET_PERCENT / 100;
    for (ClockLevel level = CLOCK_80; level < CLOCK_240; level++) {
        if (cycles <= budget_us * CLOCK_MHZ[level]) return level;
    }
    return CLOCK_240;
}

// before any frame, the top level, as for a cart's start
static Governor governor_start(void) {
    Governor governor = {.level = CLOCK_240};
    for (uint8_t i = 0; i < CLOCK_WINDOW; i++) governor.needed[i] = CLOCK_240;
    return governor;
}

// A frame that needs more than the level raises it at once; it only comes down once every frame of a whole window
// at the level fit a lower one.
static Governor governor_step(Governor governor, FrameSpan span, ClockLevel ran_at) {
    ClockLevel need = clock_needed(span, ran_at);
    governor.needed[governor.next] = need;
    governor.next = (governor.next + 1) % CLOCK_WINDOW;
    if (need > governor.level) {
        governor.level = need;
        governor.steady = 0;
        return governor;
    }
    if (governor.steady < CLOCK_WINDOW) {
        governor.steady++;
        return governor;
    }
    ClockLevel most = CLOCK_80;
    for (uint8_t i = 0; i < CLOCK_WINDOW; i++) {
        if (governor.needed[i] > most) most = governor.needed[i];
    }
    if (most < governor.level) {
        governor.level = most;
        governor.steady = 0;
    }
    return governor;
}
#endif
