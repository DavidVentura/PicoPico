#include "esp_pm.h"
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/uart.h"
#endif

// The menu, and the console's commands and installs while it shows, run at 80 MHz, and a game at 240: on battery the
// board can't afford 240 while it waits on a person or a host. esp_pm makes the switch, with light sleep off, as the
// speaker's I2S channel never stops. On the ESP32 that channel holds an APB lock, which esp_pm serves at the maximum
// when that is 240 (240 comes from another PLL setting than 80), so a game runs at 240 throughout.
static const esp_pm_config_t CPU_CLOCK_MENU_CONFIG = {.max_freq_mhz = 80, .min_freq_mhz = 80, .light_sleep_enable = false};
static const esp_pm_config_t CPU_CLOCK_GAME_CONFIG = {.max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = false};

static portMUX_TYPE cpu_clock_mux = portMUX_INITIALIZER_UNLOCKED;
static CpuClockUse cpu_clock_applied;
// what the last switch took, for the console's "clock"
static uint32_t cpu_clock_switch_us;

// Every switch here goes between PLL settings, which runs the APB clock from the crystal for a moment and garbles
// what the console UART is sending then (the answer to the console's "run" came out mangled on every launch). The
// switch waits for the UART to finish, holding stdout, which all the console's output goes through, so nothing starts
// sending meanwhile.
static void cpu_clock_configure(CpuClockUse use) {
    flockfile(stdout);
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    ESP_ERROR_CHECK(uart_wait_tx_done(CONFIG_ESP_CONSOLE_UART_NUM, portMAX_DELAY));
#endif
    int64_t start = esp_timer_get_time();
    ESP_ERROR_CHECK(esp_pm_configure(use == CPU_CLOCK_GAME ? &CPU_CLOCK_GAME_CONFIG : &CPU_CLOCK_MENU_CONFIG));
    uint32_t took = esp_timer_get_time() - start;
    funlockfile(stdout);
    portENTER_CRITICAL(&cpu_clock_mux);
    cpu_clock_applied = use;
    cpu_clock_switch_us = took;
    portEXIT_CRITICAL(&cpu_clock_mux);
}

typedef struct {
    CpuClockUse use;
    uint32_t switch_us;
} CpuClockState;

CpuClockState cpu_clock_state(void) {
    portENTER_CRITICAL(&cpu_clock_mux);
    CpuClockState state = {.use = cpu_clock_applied, .switch_us = cpu_clock_switch_us};
    portEXIT_CRITICAL(&cpu_clock_mux);
    return state;
}

// the bootloader leaves the CPU at CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ until this
void cpu_clock_init(void) {
    cpu_clock_configure(CPU_CLOCK_MENU);
}

void cpu_clock_use(CpuClockUse use) {
    if (use == cpu_clock_state().use) return;
    cpu_clock_configure(use);
}

