#include "esp_pm.h"
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/uart.h"
#endif

#include "clock_governor.c"

// The menu, and the console's commands and installs while it shows, run at 80 MHz: on battery the board can't afford
// more while it waits on a person or a host. A game runs at the level clock_governor.c picks from its frames' slack.
// esp_pm makes the switches, with light sleep off, as the speaker's I2S channel never stops.

// what the debug console asks for: the menu's and the governor's clocks, or one clock all the time, busy or idle
typedef enum { CLOCK_GOVERNED, CLOCK_PINNED } ClockMode;
typedef struct {
    ClockMode mode;
    ClockLevel pinned;
} ClockRequest;

typedef struct {
    ClockLevel max;
    ClockLevel min;
} ClockSetting;

typedef struct {
    uint32_t count;
    uint32_t min_us;
    uint32_t max_us;
    uint64_t total_us;
} ClockTimings;

// what the console's "clock" prints: frames at each running clock, what each change of it took (esp_pm switches the
// clock before esp_pm_configure returns, as the game's task calling it is busy), and how much later than asked
// delay() woke
typedef struct {
    CpuClockUse use;
    ClockMode mode;
    ClockLevel running;
    uint32_t frames[CLOCK_LEVELS];
    ClockTimings switches[CLOCK_LEVELS][CLOCK_LEVELS];
    ClockTimings oversleep;
} ClockStats;

static portMUX_TYPE clock_mux = portMUX_INITIALIZER_UNLOCKED;
static ClockRequest clock_request = {.mode = CLOCK_GOVERNED};
static ClockStats clock_stats;

// the game's task's alone
static CpuClockUse clock_use;
static Governor governor;
static ClockSetting clock_applied;
static int64_t clock_frame_mark_us;
static uint64_t clock_frame_slept_us;

static ClockTimings clock_timings_add(ClockTimings t, uint32_t us) {
    t.min_us = t.count == 0 ? us : MIN(t.min_us, us);
    t.max_us = MAX(t.max_us, us);
    t.count++;
    t.total_us += us;
    return t;
}

// A switch to or from 240 MHz goes between PLL settings, which runs the APB clock from the crystal for a moment and
// garbles what the console UART is sending then. Such a switch waits for the UART to finish, holding stdout, which all
// the console's output goes through, so nothing starts sending meanwhile; 80 and 160 share a PLL setting, and those
// switches don't wait on the console.
static void clock_configure(ClockSetting want) {
    if (want.max == clock_applied.max && want.min == clock_applied.min) return;
    esp_pm_config_t config = {.max_freq_mhz = CLOCK_MHZ[want.max], .min_freq_mhz = CLOCK_MHZ[want.min],
                              .light_sleep_enable = false};
    bool pll_changes = (want.max == CLOCK_240) != (clock_applied.max == CLOCK_240) ||
                       (want.min == CLOCK_240) != (clock_applied.min == CLOCK_240);
    if (pll_changes) flockfile(stdout);
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    if (pll_changes) ESP_ERROR_CHECK(uart_wait_tx_done(CONFIG_ESP_CONSOLE_UART_NUM, portMAX_DELAY));
#endif
    int64_t start = esp_timer_get_time();
    ESP_ERROR_CHECK(esp_pm_configure(&config));
    uint32_t took = esp_timer_get_time() - start;
    if (pll_changes) funlockfile(stdout);
    portENTER_CRITICAL(&clock_mux);
    clock_stats.switches[clock_applied.max][want.max] = clock_timings_add(clock_stats.switches[clock_applied.max][want.max], took);
    clock_stats.running = want.max;
    portEXIT_CRITICAL(&clock_mux);
    clock_applied = want;
}

static void clock_apply(void) {
    portENTER_CRITICAL(&clock_mux);
    ClockRequest request = clock_request;
    clock_stats.use = clock_use;
    clock_stats.mode = request.mode;
    portEXIT_CRITICAL(&clock_mux);
    if (request.mode == CLOCK_PINNED) {
        clock_configure((ClockSetting){.max = request.pinned, .min = request.pinned});
        return;
    }
    if (clock_use == CPU_CLOCK_MENU) {
        clock_configure((ClockSetting){.max = CLOCK_80, .min = CLOCK_80});
        return;
    }
    clock_configure((ClockSetting){.max = governor.level, .min = CLOCK_80});
}

void cpu_clock_init(void) {
    // the bootloader leaves the CPU at CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, busy or idle
    clock_applied = (ClockSetting){.max = CLOCK_240, .min = CLOCK_240};
    clock_stats.running = CLOCK_240;
    clock_use = CPU_CLOCK_MENU;
    governor = governor_start();
    clock_apply();
    clock_frame_mark_us = esp_timer_get_time();
}

void cpu_clock_use(CpuClockUse use) {
    clock_use = use;
    // a game starts at the top, which its start's loading needs anyway, and comes down as its frames allow
    if (use == CPU_CLOCK_GAME) governor = governor_start();
    clock_apply();
}

// the game's task, each frame at gfx_flip
void cpu_clock_frame(void) {
    int64_t now_us = esp_timer_get_time();
    FrameSpan span = {.busy_us = now_us - clock_frame_mark_us - clock_frame_slept_us, .slept_us = clock_frame_slept_us};
    clock_frame_mark_us = now_us;
    clock_frame_slept_us = 0;
    ClockLevel ran_at = clock_applied.max;
    portENTER_CRITICAL(&clock_mux);
    clock_stats.frames[ran_at]++;
    portEXIT_CRITICAL(&clock_mux);
    if (clock_use == CPU_CLOCK_GAME) governor = governor_step(governor, span, ran_at);
    clock_apply();
}

// the game's task, after each sleep in delay()
void cpu_clock_slept(uint64_t asked_us, uint64_t slept_us) {
    clock_frame_slept_us += slept_us;
    portENTER_CRITICAL(&clock_mux);
    clock_stats.oversleep = clock_timings_add(clock_stats.oversleep, slept_us > asked_us ? slept_us - asked_us : 0);
    portEXIT_CRITICAL(&clock_mux);
}

void cpu_clock_request(ClockRequest request) {
    portENTER_CRITICAL(&clock_mux);
    clock_request = request;
    portEXIT_CRITICAL(&clock_mux);
}

ClockStats cpu_clock_stats(void) {
    portENTER_CRITICAL(&clock_mux);
    ClockStats stats = clock_stats;
    portEXIT_CRITICAL(&clock_mux);
    return stats;
}
