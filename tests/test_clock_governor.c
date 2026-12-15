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

static Governor run(Governor g, int frames, FrameSpan s) {
    for (int i = 0; i < frames; i++) g = governor_step(g, s, g.level);
    return g;
}

static void test_steps(void) {
    Governor g = governor_start();
    assert(g.level == CLOCK_240);
    // a window at the top fitting 80 is needed before it comes down, and then it comes down all the way
    g = run(g, CLOCK_WINDOW, span(2000, 31000));
    assert(g.level == CLOCK_240);
    g = run(g, 1, span(2000, 31000));
    assert(g.level == CLOCK_80);
    // one frame needing 160 raises it at once
    g = governor_step(g, span(26000, 7000), CLOCK_80);
    assert(g.level == CLOCK_160);
    // a raised level holds for a window before coming down
    g = run(g, CLOCK_WINDOW, span(6000, 27000));
    assert(g.level == CLOCK_160);
    g = run(g, 1, span(6000, 27000));
    assert(g.level == CLOCK_80);
    // an overrun goes straight to the top
    g = governor_step(g, span(40000, 0), CLOCK_80);
    assert(g.level == CLOCK_240);
}

int main(void) {
    test_needed();
    test_steps();
    printf("test_clock_governor: ok\n");
    return 0;
}
