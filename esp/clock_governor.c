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
// How long every frame has to have fit a lower level, and a level has to have been kept, before stepping down. A
// time rather than a count of frames, so a cart drawing more frames a second doesn't step down sooner.
#define CLOCK_WINDOW_US (3 * 1000 * 1000)

typedef struct {
    ClockLevel level;
    // the time from the governor's start to the end of the last frame it stepped, its frames' spans added up
    uint64_t now_us;
    uint64_t level_since_us;
    // when a frame last needed each level: the lowest level every frame of a window fit is the lowest one no frame of
    // the window needed more than, so this is as exact as keeping each frame's need, at a size that doesn't grow with
    // the frame rate
    uint64_t needed_at_us[CLOCK_LEVELS];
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

// before any frame, the top level, as for a cart's start, which counts as a frame that needed it
static Governor governor_start(void) {
    return (Governor){.level = CLOCK_240};
}

// A frame that needs more than the level raises it at once; it only comes down once every frame of a whole window
// at the level fit a lower one.
static Governor governor_step(Governor governor, FrameSpan span, ClockLevel ran_at) {
    ClockLevel need = clock_needed(span, ran_at);
    governor.now_us += span.busy_us + span.slept_us;
    governor.needed_at_us[need] = governor.now_us;
    if (need > governor.level) {
        governor.level = need;
        governor.level_since_us = governor.now_us;
        return governor;
    }
    if (governor.now_us - governor.level_since_us < CLOCK_WINDOW_US) return governor;
    ClockLevel lowest = governor.level;
    while (lowest > CLOCK_80 && governor.now_us - governor.needed_at_us[lowest] >= CLOCK_WINDOW_US) lowest--;
    if (lowest < governor.level) {
        governor.level = lowest;
        governor.level_since_us = governor.now_us;
    }
    return governor;
}
#endif
