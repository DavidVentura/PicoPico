#include <assert.h>
#include <stdio.h>
#include "clock_governor.c"

// The ESP's clock governor (esp/clock_governor.c): which level a frame needs from its work and slack, a frame that
// overran raising it to the top at once, a frame needing more raising it at once, and the level coming down only
// once a whole window at it fit lower.

static FrameSpan span(uint64_t busy_us, uint64_t slept_us) {
    return (FrameSpan){.busy_us = busy_us, .slept_us = slept_us};
}

static void test_needed(void) {
    // 8 ms of a 33 ms frame at 240 is 24 ms at 80, within three quarters of the frame
    assert(clock_needed(span(8000, 25000), CLOCK_240) == CLOCK_80);
    // 10 ms at 240 would be 30 ms at 80, over; 15 ms at 160 fits
    assert(clock_needed(span(10000, 23000), CLOCK_240) == CLOCK_160);
    assert(clock_needed(span(20000, 13000), CLOCK_240) == CLOCK_240);
    // measured at 80, the same work is the same cycles
    assert(clock_needed(span(24000, 9000), CLOCK_80) == CLOCK_80);
    assert(clock_needed(span(26000, 7000), CLOCK_80) == CLOCK_160);
    // no sleep at all is an overrun, however little the work
    assert(clock_needed(span(100, 0), CLOCK_80) == CLOCK_240);
}

static Governor run(Governor g, uint64_t frames, FrameSpan s) {
    for (uint64_t i = 0; i < frames; i++) g = governor_step(g, s, g.level);
    return g;
}

static FrameSpan light(uint64_t period_us) {
    return span(period_us / 20, period_us - period_us / 20);
}

// the same cycles at any level, over what 80 fits and within what 160 does
static FrameSpan needing_160(uint64_t period_us, ClockLevel ran_at) {
    uint64_t busy_us = period_us * 64 / CLOCK_MHZ[ran_at];
    return span(busy_us, period_us - busy_us);
}

// the frames of a span's period that take the window or more
static uint64_t window_frames(uint64_t period_us) {
    return (CLOCK_WINDOW_US + period_us - 1) / period_us;
}

static void test_steps(uint64_t period_us) {
    uint64_t window = window_frames(period_us);
    Governor g = governor_start();
    assert(g.level == CLOCK_240);
    assert(clock_needed(light(period_us), CLOCK_240) == CLOCK_80);
    assert(clock_needed(needing_160(period_us, CLOCK_240), CLOCK_240) == CLOCK_160);
    // a window at the top fitting 80 is needed before it comes down, and then it comes down all the way
    g = run(g, window - 1, light(period_us));
    assert(g.level == CLOCK_240);
    g = run(g, 1, light(period_us));
    assert(g.level == CLOCK_80);
    // one frame needing 160 raises it at once
    g = governor_step(g, needing_160(period_us, CLOCK_80), CLOCK_80);
    assert(g.level == CLOCK_160);
    // a raised level holds for a window before coming down
    g = run(g, window - 1, light(period_us));
    assert(g.level == CLOCK_160);
    g = run(g, 1, light(period_us));
    assert(g.level == CLOCK_80);
    // an overrun goes straight to the top
    g = governor_step(g, span(period_us, 0), CLOCK_80);
    assert(g.level == CLOCK_240);
    // one frame needing 160 halfway through the window keeps the level from going below 160 until a window after it,
    // and it comes down to 160 once the top has been held a window
    g = run(g, window / 2, light(period_us));
    g = governor_step(g, needing_160(period_us, CLOCK_240), CLOCK_240);
    assert(g.level == CLOCK_240);
    g = run(g, window - window / 2 - 2, light(period_us));
    assert(g.level == CLOCK_240);
    g = run(g, 1, light(period_us));
    assert(g.level == CLOCK_160);
    // the frame needing 160 a window behind, 160 still has to be held a whole window
    g = run(g, window / 2 + 1, light(period_us));
    assert(g.level == CLOCK_160);
    g = run(g, window - window / 2 - 2, light(period_us));
    assert(g.level == CLOCK_160);
    g = run(g, 1, light(period_us));
    assert(g.level == CLOCK_80);
}

int main(void) {
    test_needed();
    test_steps(33333);
    test_steps(16667);
    printf("test_clock_governor: ok\n");
    return 0;
}
