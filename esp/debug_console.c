#include <string.h>
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "soc/dport_reg.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Lets a host drive the console over the USB serial port, one command per line:
//   press BUTTONS [POLLS]   press for that many input polls (default 2); BUTTONS is any of l r u d o x p (pause)
//   hold BUTTONS            keep pressed until release
//   release
//   perf on|off             every second, print the average update, draw and idle time per frame
//   prof on|off             sample where the game's core spends its time; off prints "prof ADDR COUNT" per
//                           16-byte block of code, then "prof end" (scripts/esp_console.py names the functions)
//   shot                    print the screen: "shot:" and the palette's 16 rgb565 colors, then one line of hex
//                           per row (two pixels per byte, low nibble first), then "shot end"
//   speaker tone HZ         a pure sine instead of the cart's sound; 0 returns to the cart
//   speaker stats           how many times the sound ran dry since boot
//   speaker SHIFT DRIVE     drive the speaker differently while it plays: samples scaled down by 2^SHIFT (0-4),
//                           pin drive strength DRIVE (0-3)
// Remote buttons add to the physical ones, so everything that reads input sees them.

#define CONSOLE_UART UART_NUM_0
static const char CONSOLE_BUTTONS[BUTTON_COUNT] = {'l', 'r', 'u', 'd', 'o', 'x', 'p'};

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

// Core 0's program counter, read from core 1 through the CPU's trace registers, so sampling neither
// interrupts nor slows the game. Samples are counted per 16-byte block of code in an open-addressing table.
#define PROF_SLOTS 8192
typedef struct {
    uint32_t block;
    uint32_t count;
} ProfBucket;
static ProfBucket* prof_buckets;
static volatile bool prof_running;
static uint32_t prof_samples, prof_lost;

static void prof_record(uint32_t pc) {
    uint32_t block = pc & ~0xFu;
    for (uint32_t i = (block >> 4) * 2654435761u % PROF_SLOTS, n = 0; n < PROF_SLOTS; i = (i + 1) % PROF_SLOTS, n++) {
        if (prof_buckets[i].block == block || prof_buckets[i].count == 0) {
            prof_buckets[i].block = block;
            prof_buckets[i].count++;
            return;
        }
    }
    prof_lost++;
}

static void prof_task(void* arg) {
    while (prof_running) {
        for (int i = 0; i < 200; i++) {
            prof_record(DPORT_REG_READ(DPORT_PRO_CPU_RECORD_PDEBUGPC_REG));
            prof_samples++;
            esp_rom_delay_us(50);
        }
        // the other tasks on this core, and its idle task, get their turn
        vTaskDelay(1);
    }
    vTaskDelete(NULL);
}

static void prof_start() {
    if (prof_running) return;
    // samples go to PSRAM: they are written far less often than the game touches internal RAM
    prof_buckets = heap_caps_calloc(PROF_SLOTS, sizeof(ProfBucket), MALLOC_CAP_SPIRAM);
    if (prof_buckets == NULL) {
        printf("console: no memory for profiling\n");
        return;
    }
    prof_samples = prof_lost = 0;
    DPORT_REG_SET_BIT(DPORT_PRO_CPU_RECORD_CTRL_REG, DPORT_PRO_CPU_PDEBUG_ENABLE | DPORT_PRO_CPU_RECORD_ENABLE);
    prof_running = true;
    xTaskCreatePinnedToCore(prof_task, "prof", 2048, NULL, 1, NULL, 1);
}

static void prof_stop() {
    if (!prof_running) return;
    prof_running = false;
    // the sampler finishes its batch and exits
    vTaskDelay(pdMS_TO_TICKS(50));
    DPORT_REG_CLR_BIT(DPORT_PRO_CPU_RECORD_CTRL_REG, DPORT_PRO_CPU_RECORD_ENABLE);
    printf("prof samples %lu lost %lu\n", (unsigned long)prof_samples, (unsigned long)prof_lost);
    for (uint32_t i = 0; i < PROF_SLOTS; i++) {
        if (prof_buckets[i].count) printf("prof %08lx %lu\n", (unsigned long)prof_buckets[i].block, (unsigned long)prof_buckets[i].count);
    }
    printf("prof end\n");
    free(prof_buckets);
    prof_buckets = NULL;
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
    if (strcmp(line, "prof on") == 0) {
        prof_start();
        return;
    }
    if (strcmp(line, "prof off") == 0) {
        prof_stop();
        return;
    }
    if (strncmp(line, "speaker tone ", 13) == 0) {
        speaker_tone_hz = strtoul(line + 13, NULL, 10);
        printf("speaker: tone %u Hz\n", speaker_tone_hz);
        return;
    }
    if (strcmp(line, "speaker stats") == 0) {
        printf("speaker: %lu underruns\n", (unsigned long)speaker_underruns);
        return;
    }
    if (strncmp(line, "speaker ", 8) == 0) {
        char* p = line + 8;
        unsigned long shift = strtoul(p, &p, 10);
        unsigned long drive = strtoul(p, &p, 10);
        if (shift > 4 || drive > 3 || *p != '\0') {
            printf("console: bad speaker settings in '%s'\n", line);
            return;
        }
        speaker_tune((SpeakerTuning){.shift = shift, .drive = drive});
        printf("speaker: shift %lu drive %lu\n", shift, drive);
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
