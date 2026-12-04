#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "src/frame_report.c"

// Built twice: as a host backend, which knows only wall time, and with ESP_BACKEND, whose clock also has the task's
// running time.

typedef struct {
    uint32_t wall_us;
    uint32_t cpu_us;
} Phase;

static TaskTime advance(TaskTime at, Phase phase) {
    return (TaskTime){
        .wall_us = at.wall_us + phase.wall_us,
#if defined(ESP_BACKEND)
        .cpu_us = at.cpu_us + phase.cpu_us,
#endif
    };
}

static FrameStamps frame(TaskTime start, Phase update, Phase draw, Phase flip, DrawOutcome outcome) {
    TaskTime updated = advance(start, update);
    TaskTime drawn = advance(updated, draw);
    return (FrameStamps){.start = start, .updated = updated, .drawn = drawn, .flipped = advance(drawn, flip), .draw = outcome};
}

static void expect_lines(const FrameWindow* window, const char* expected) {
    char lines[640];
    frame_window_format(window, lines, sizeof(lines));
    if (strcmp(lines, expected) == 0) return;
    printf("expected:\n%sgot:\n%s", expected, lines);
    assert(false);
}

// 30 frames at 30 fps; every tenth skips its draw, and the one after each skip runs long
static void paced_window(void) {
    FrameWindow window = frame_window_start(30);
    TaskTime at = {0};
    for (int i = 0; i < 30; i++) {
        bool skipped = i % 10 == 9;
        bool long_draw = i % 10 == 0 && i > 0;
        Phase update = {.wall_us = 9000, .cpu_us = 8000};
        Phase draw = skipped ? (Phase){.wall_us = 0, .cpu_us = 0}
                   : long_draw ? (Phase){.wall_us = 30000, .cpu_us = 29000}
                   : (Phase){.wall_us = 12000, .cpu_us = 11500};
        // the flip waits out the rest of the frame, or presents at once after a long one
        uint32_t used = update.wall_us + draw.wall_us;
        Phase flip = {.wall_us = used < 33333 ? 33333 - used : 1000, .cpu_us = 500};
        FrameStamps stamps = frame(at, update, draw, flip, skipped ? DRAW_SKIPPED : DRAW_RAN);
        window = frame_window_add(window, stamps);
        at = stamps.flipped;
    }
    assert(window.frames == 30);
    assert(window.drawn == 27);
    assert(window.skipped == 3);
    assert(window.over_budget == 2);
    // 3 skipped frames of 33333 us, 2 long ones of 40000 us, 25 of 33333 us; 27 shown in 1013324 us
#if defined(ESP_BACKEND)
    // draw: (25 * 11500 + 2 * 29000) / 27 cpu, (25 * 500 + 2 * 1000) / 27 waiting
    expect_lines(&window, "frames: 30 in 1013 ms, 26.6 drawn per second, target 30, 2 over budget, 3 draws skipped\n"
                          "cpu: update 8000 us, draw 12796 us, flip 500 us; waiting: update 1000 us, draw 537 us, flip 12277 us\n"
                          "frame: work 20016 us, blocked on display 0 us, pacing sleep 0 us, other waiting 13760 us\n"
                          "display: busy - us per frame, convert - us, spi wait - us, other - us; 0 frames, 0 per pixel\n");
#else
    expect_lines(&window, "frames: 30 in 1013 ms, 26.6 drawn per second, target 30, 2 over budget, 3 draws skipped\n"
                          "wall: update 9000 us, draw 13333 us, flip 12777 us; wall time only, this backend doesn't measure cpu time\n");
#endif
}

// a cart without _update isn't paced and has no budget; without _draw, its update draws every frame
static void unpaced_window(void) {
    FrameWindow window = frame_window_start(0);
    TaskTime at = {0};
    for (int i = 0; i < 4; i++) {
        FrameStamps stamps = frame(at, (Phase){.wall_us = 50000, .cpu_us = 50000}, (Phase){0},
                                   (Phase){.wall_us = 10000, .cpu_us = 2000}, DRAW_ABSENT);
        window = frame_window_add(window, stamps);
        at = stamps.flipped;
    }
    assert(window.over_budget == 0);
#if defined(ESP_BACKEND)
    expect_lines(&window, "frames: 4 in 240 ms, 16.6 drawn per second, no target, 0 draws skipped\n"
                          "cpu: update 50000 us, draw - us, flip 2000 us; waiting: update 0 us, draw - us, flip 8000 us\n"
                          "frame: work 52000 us, blocked on display 0 us, pacing sleep 0 us, other waiting 8000 us\n"
                          "display: busy - us per frame, convert - us, spi wait - us, other - us; 0 frames, 0 per pixel\n");
#else
    expect_lines(&window, "frames: 4 in 240 ms, 16.6 drawn per second, no target, 0 draws skipped\n"
                          "wall: update 50000 us, draw - us, flip 10000 us; wall time only, this backend doesn't measure cpu time\n");
#endif
}

#if defined(ESP_BACKEND)
// the run time counter is read a moment before the wall clock, so a phase spent wholly running can show a little
// more cpu than wall time; it comes out as a small negative wait rather than wrapping around
static void running_phase_reads_apart(void) {
    FrameWindow window = frame_window_start(60);
    FrameStamps stamps = {
        .start = {.wall_us = 1000, .cpu_us = 997},
        .updated = {.wall_us = 6000, .cpu_us = 5999},
        .drawn = {.wall_us = 9000, .cpu_us = 8000},
        .flipped = {.wall_us = 16000, .cpu_us = 8500},
        .draw = DRAW_RAN,
    };
    window = frame_window_add(window, stamps);
    expect_lines(&window, "frames: 1 in 15 ms, 66.6 drawn per second, target 60, 0 over budget, 0 draws skipped\n"
                          "cpu: update 5002 us, draw 2001 us, flip 500 us; waiting: update -2 us, draw 999 us, flip 6500 us\n"
                          "frame: work 7503 us, blocked on display 0 us, pacing sleep 0 us, other waiting 7497 us\n"
                          "display: busy - us per frame, convert - us, spi wait - us, other - us; 0 frames, 0 per pixel\n");
}

// a frame's time splits into the game's work, waiting for the display task to give the snapshot back, sleeping
// to pace the frame, and the rest; the display task's frames over the same span report beside it
static void display_accounting(void) {
    FrameWindow window = frame_window_start(30);
    DisplayTotals display = {.frames = 10, .per_pixel_frames = 4, .convert_us = 1000, .spi_wait_us = 2000, .busy_us = 5000};
    TaskTime at = {.wall_us = 100000, .cpu_us = 50000, .display_wait_us = 7000, .sleep_us = 9000, .display = display};
    for (int i = 0; i < 2; i++) {
        TaskTime updated = at;
        updated.wall_us += 10000;
        updated.cpu_us += 10000;
        TaskTime flipped = updated;
        flipped.wall_us += 23333;
        flipped.cpu_us += 1000;
        flipped.display_wait_us += 5000;
        flipped.sleep_us += 17000;
        flipped.display.frames++;
        flipped.display.per_pixel_frames++;
        flipped.display.convert_us += 3000;
        flipped.display.spi_wait_us += 6000;
        flipped.display.busy_us += 13000;
        FrameStamps stamps = {.start = at, .updated = updated, .drawn = updated, .flipped = flipped, .draw = DRAW_ABSENT};
        window = frame_window_add(window, stamps);
        at = flipped;
    }
    expect_lines(&window, "frames: 2 in 66 ms, 30.0 drawn per second, target 30, 0 over budget, 0 draws skipped\n"
                          "cpu: update 10000 us, draw - us, flip 1000 us; waiting: update 0 us, draw - us, flip 22333 us\n"
                          "frame: work 11000 us, blocked on display 5000 us, pacing sleep 17000 us, other waiting 333 us\n"
                          "display: busy 13000 us per frame, convert 3000 us, spi wait 6000 us, other 4000 us; 2 frames, 2 per pixel\n");
}
#endif

int main(void) {
    paced_window();
    unpaced_window();
#if defined(ESP_BACKEND)
    running_phase_reads_apart();
    display_accounting();
#endif
    printf("frame report ok\n");
    return 0;
}
