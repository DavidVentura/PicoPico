#ifndef FRAME_REPORT
#define FRAME_REPORT
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include "backend.h"

// The perf report: each frame's update, draw and flip timed with task_time(), summed over a window of frames.
// Where the backend measures CPU time, each phase splits into the task's own work and the time it waited (blocked
// on the display or a lock, or preempted), so frames that wait differently compare by the work they did.

#define FRAME_WINDOW_FRAMES 60

typedef enum { DRAW_RAN, DRAW_SKIPPED, DRAW_ABSENT } DrawOutcome;

typedef struct {
    TaskTime start;
    TaskTime updated;
    TaskTime drawn;
    TaskTime flipped;
    DrawOutcome draw;
} FrameStamps;

typedef struct {
    // the cart's frame rate, 0 for a cart without _update or _update60, which isn't paced; _set_fps can make it anything
    int16_t target_fps;
    uint16_t frames;
    // frames whose _draw ran
    uint16_t drawn;
    uint16_t skipped;
    // frames whose update and draw took longer than a frame at the target rate
    uint16_t over_budget;
    TaskTime first_start;
    TaskTime last_end;
    TaskTime update;
    // skipped draws add the moment it took to skip them
    TaskTime draw;
    TaskTime flip;
} FrameWindow;

static FrameWindow frame_window_start(int16_t target_fps) {
    return (FrameWindow){.target_fps = target_fps};
}

static TaskTime task_time_add(TaskTime total, TaskTime from, TaskTime to) {
    return (TaskTime){
        .wall_us = total.wall_us + (to.wall_us - from.wall_us),
#if defined(ESP_BACKEND)
        .cpu_us = total.cpu_us + (to.cpu_us - from.cpu_us),
        .display_wait_us = total.display_wait_us + (to.display_wait_us - from.display_wait_us),
        .sleep_us = total.sleep_us + (to.sleep_us - from.sleep_us),
        .cycles = total.cycles + (uint32_t)(to.cycles - from.cycles),
        .events = {total.events[0] + (uint32_t)(to.events[0] - from.events[0]),
                   total.events[1] + (uint32_t)(to.events[1] - from.events[1])},
#endif
    };
}

static FrameWindow frame_window_add(FrameWindow window, FrameStamps frame) {
    FrameWindow next = window;
    if (window.frames == 0) next.first_start = frame.start;
    next.last_end = frame.flipped;
    next.frames++;
    next.drawn += frame.draw == DRAW_RAN;
    next.skipped += frame.draw == DRAW_SKIPPED;
    uint64_t busy_us = frame.drawn.wall_us - frame.start.wall_us;
    next.over_budget += window.target_fps > 0 && busy_us * window.target_fps > 1000000;
    next.update = task_time_add(window.update, frame.start, frame.updated);
    next.draw = task_time_add(window.draw, frame.updated, frame.drawn);
    next.flip = task_time_add(window.flip, frame.drawn, frame.flipped);
    return next;
}

// a phase's average in us; draws average over the frames that drew, and "-" stands for none
static void frame_average(char* out, size_t size, int64_t total_us, uint32_t frames) {
    if (frames == 0) {
        snprintf(out, size, "-");
        return;
    }
    snprintf(out, size, "%" PRId64, total_us / frames);
}

// the report's lines for a window of at least one frame, each ending in a newline
static void frame_window_format(const FrameWindow* window, char* out, size_t size) {
    uint64_t span_us = window->last_end.wall_us - window->first_start.wall_us;
    assert(window->frames > 0 && span_us > 0);
    // a cart without _draw draws in its update, so only skipped draws leave a frame on the screen unchanged
    uint64_t shown = window->frames - window->skipped;
    uint64_t shown_tenths = shown * 10000000 / span_us;
    char target[48];
    if (window->target_fps <= 0) snprintf(target, sizeof(target), "no target");
    else snprintf(target, sizeof(target), "target %d, %u over budget", window->target_fps, window->over_budget);
    int written = snprintf(out, size, "frames: %u in %" PRIu64 " ms, %" PRIu64 ".%" PRIu64 " drawn per second, %s, %u draws skipped\n",
                           window->frames, span_us / 1000, shown_tenths / 10, shown_tenths % 10, target, window->skipped);
    out += written;
    size -= written;
    char update[24], draw[24], flip[24];
#if defined(ESP_BACKEND)
    frame_average(update, sizeof(update), window->update.cpu_us, window->frames);
    frame_average(draw, sizeof(draw), window->draw.cpu_us, window->drawn);
    frame_average(flip, sizeof(flip), window->flip.cpu_us, window->frames);
    // the counters and the wall clock are read a moment apart, so a phase that never waits can come out a few us
    // negative
    char update_wait[24], draw_wait[24], flip_wait[24];
    frame_average(update_wait, sizeof(update_wait), (int64_t)(window->update.wall_us - window->update.cpu_us), window->frames);
    frame_average(draw_wait, sizeof(draw_wait), (int64_t)(window->draw.wall_us - window->draw.cpu_us), window->drawn);
    frame_average(flip_wait, sizeof(flip_wait), (int64_t)(window->flip.wall_us - window->flip.cpu_us), window->frames);
    written = snprintf(out, size, "cpu: update %s us, draw %s us, flip %s us; waiting: update %s us, draw %s us, flip %s us\n",
                       update, draw, flip, update_wait, draw_wait, flip_wait);
    out += written;
    size -= written;
    // the whole frame's time, which adds up to its period: the task's work, then what it waited for
    uint64_t wall = window->update.wall_us + window->draw.wall_us + window->flip.wall_us;
    uint64_t work = window->update.cpu_us + window->draw.cpu_us + window->flip.cpu_us;
    uint64_t display_wait = window->update.display_wait_us + window->draw.display_wait_us + window->flip.display_wait_us;
    uint64_t sleep = window->update.sleep_us + window->draw.sleep_us + window->flip.sleep_us;
    char frame_work[24], frame_display[24], frame_sleep[24], frame_other[24];
    frame_average(frame_work, sizeof(frame_work), work, window->frames);
    frame_average(frame_display, sizeof(frame_display), display_wait, window->frames);
    frame_average(frame_sleep, sizeof(frame_sleep), sleep, window->frames);
    frame_average(frame_other, sizeof(frame_other), (int64_t)(wall - work - display_wait - sleep), window->frames);
    written = snprintf(out, size, "frame: work %s us, blocked on display %s us, pacing sleep %s us, other waiting %s us\n",
                       frame_work, frame_display, frame_sleep, frame_other);
    out += written;
    size -= written;
    // the display task's frames in the same span; it may present one frame more or fewer than the game flipped
    DisplayTotals first = window->first_start.display, last = window->last_end.display;
    uint32_t displayed = last.frames - first.frames;
    uint64_t busy = last.busy_us - first.busy_us;
    uint64_t convert = last.convert_us - first.convert_us;
    uint64_t spi_wait = last.spi_wait_us - first.spi_wait_us;
    char display_busy[24], display_convert[24], display_spi[24], display_other[24];
    frame_average(display_busy, sizeof(display_busy), busy, displayed);
    frame_average(display_convert, sizeof(display_convert), convert, displayed);
    frame_average(display_spi, sizeof(display_spi), spi_wait, displayed);
    frame_average(display_other, sizeof(display_other), (int64_t)(busy - convert - spi_wait), displayed);
    snprintf(out, size, "display: busy %s us per frame, convert %s us, spi wait %s us, other %s us; %" PRIu32 " frames, %" PRIu32 " per pixel\n",
             display_busy, display_convert, display_spi, display_other, displayed, last.per_pixel_frames - first.per_pixel_frames);
#else
    frame_average(update, sizeof(update), window->update.wall_us, window->frames);
    frame_average(draw, sizeof(draw), window->draw.wall_us, window->drawn);
    frame_average(flip, sizeof(flip), window->flip.wall_us, window->frames);
    snprintf(out, size, "wall: update %s us, draw %s us, flip %s us; wall time only, this backend doesn't measure cpu time\n",
             update, draw, flip);
#endif
}
#endif
