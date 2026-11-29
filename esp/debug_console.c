#include <string.h>
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Lets a host drive the console over the USB serial port, one command per line:
//   press BUTTONS [POLLS]   press for that many input polls (default 2); BUTTONS is any of l r u d o x
//   hold BUTTONS            keep pressed until release
//   release
//   perf on|off             every second, print the average update, draw and idle time per frame
//   shot                    print the screen: "shot:" and the palette's 16 rgb565 colors, then one line of hex
//                           per row (two pixels per byte, low nibble first), then "shot end"
// Remote buttons add to the physical ones, so everything that reads input sees them.

#define CONSOLE_UART UART_NUM_0
static const char CONSOLE_BUTTONS[6] = {'l', 'r', 'u', 'd', 'o', 'x'};

static portMUX_TYPE console_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t console_held;
static uint8_t console_pulse;
static uint16_t console_pulse_polls;
static bool console_perf;

static bool parse_buttons(const char* s, uint8_t* mask) {
    *mask = 0;
    for (; *s && *s != ' '; s++) {
        const char* key = memchr(CONSOLE_BUTTONS, *s, sizeof(CONSOLE_BUTTONS));
        if (key == NULL) return false;
        *mask |= 1 << (key - CONSOLE_BUTTONS);
    }
    return *mask != 0;
}

static void console_command(char* line) {
    uint8_t mask;
    if (strncmp(line, "press ", 6) == 0) {
        if (!parse_buttons(line + 6, &mask)) {
            printf("console: bad buttons in '%s'\n", line);
            return;
        }
        const char* polls = strchr(line + 6, ' ');
        int n = polls ? atoi(polls + 1) : 2;
        portENTER_CRITICAL(&console_mux);
        console_pulse = mask;
        console_pulse_polls = n > 0 ? n : 2;
        portEXIT_CRITICAL(&console_mux);
        return;
    }
    if (strncmp(line, "hold ", 5) == 0) {
        if (!parse_buttons(line + 5, &mask)) {
            printf("console: bad buttons in '%s'\n", line);
            return;
        }
        portENTER_CRITICAL(&console_mux);
        console_held = mask;
        portEXIT_CRITICAL(&console_mux);
        return;
    }
    if (strcmp(line, "release") == 0) {
        portENTER_CRITICAL(&console_mux);
        console_held = 0;
        console_pulse_polls = 0;
        portEXIT_CRITICAL(&console_mux);
        return;
    }
    if (strcmp(line, "perf on") == 0 || strcmp(line, "perf off") == 0) {
        console_perf = line[6] == 'n';
        return;
    }
    if (strcmp(line, "shot") == 0) {
        // read while the game keeps drawing, so a row can mix two frames; good enough to see what's on screen
        printf("shot:");
        for (uint8_t i = 0; i < 16; i++) printf(" %04x", palette[i]);
        printf("\n");
        for (uint8_t y = 0; y < SCREEN_HEIGHT; y++) {
            for (uint8_t x = 0; x < SCREEN_WIDTH / 2; x++) printf("%02x", frontbuffer[y * SCREEN_WIDTH / 2 + x]);
            printf("\n");
        }
        printf("shot end\n");
        return;
    }
    printf("console: unknown command '%s'\n", line);
}

static void console_task(void* arg) {
    char line[64];
    uint8_t len = 0;
    while (true) {
        uint8_t c;
        if (uart_read_bytes(CONSOLE_UART, &c, 1, portMAX_DELAY) != 1) continue;
        if (c == '\r') continue;
        if (c != '\n') {
            // an overlong line is cut, then rejected as an unknown command
            if (len < sizeof(line) - 1) line[len++] = c;
            continue;
        }
        line[len] = '\0';
        len = 0;
        console_command(line);
    }
}

void debug_console_start() {
    // the driver makes reads block; output keeps going through the same UART
    ESP_ERROR_CHECK(uart_driver_install(CONSOLE_UART, 256, 0, 0, NULL, 0));
    xTaskCreatePinnedToCore(console_task, "console", 3072, NULL, 1, NULL, 1);
}

// the remote buttons for this input poll, each bit one of buttons[]
uint8_t debug_console_buttons() {
    portENTER_CRITICAL(&console_mux);
    uint8_t mask = console_held;
    if (console_pulse_polls > 0) {
        mask |= console_pulse;
        console_pulse_polls--;
    }
    portEXIT_CRITICAL(&console_mux);
    return mask;
}

// called once per frame by the main loop with that frame's timings
void debug_console_frame(uint32_t update_us, uint32_t draw_us, uint32_t idle_us) {
    static uint64_t update, draw, idle;
    static uint16_t frames;
    if (!console_perf) return;
    update += update_us;
    draw += draw_us;
    idle += idle_us;
    frames++;
    if (frames < 60) return;
    printf("perf: update %lu us, draw %lu us, idle %lu us per frame; free internal %u, psram %u\n",
           (unsigned long)(update / frames), (unsigned long)(draw / frames), (unsigned long)(idle / frames),
           heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    update = draw = idle = 0;
    frames = 0;
}
