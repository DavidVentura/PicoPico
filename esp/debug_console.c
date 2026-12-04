#include <string.h>
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "soc/dport_reg.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cart_store.h"
#include "frame_report.c"

// Lets a host drive the console over the USB serial port, one command per line:
//   press BUTTONS [POLLS]   press for that many input polls (default 2); BUTTONS is any of l r u d o x p (pause)
//   hold BUTTONS            keep pressed until release
//   release
//   perf on|off             every 60 frames, print src/frame_report.c's lines:
//                             frames: N in MS ms, F drawn per second, target T, O over budget, S draws skipped
//                             cpu: update U us, draw D us, flip F us; waiting: update U us, draw D us, flip F us
//                           cpu is the game task's own running time (stalls on memory included), waiting the rest
//                           of the phase's wall time (blocked or preempted); draw averages over the frames that
//                           drew, update and flip over all. A frame is over budget when its update and draw took
//                           longer than 1/T s.
//                             frame: work W us, blocked on display B us, pacing sleep S us, other waiting O us
//                           accounts for a whole frame: the game task's cpu, its wait in gfx_flip for the display
//                           task to free the snapshot, its sleep in delay(), and the rest (locks, preemption)
//                             display: busy B us per frame, convert C us, spi wait W us, other O us; N frames, P per pixel
//                           is the display task over the same span: from taking a snapshot to freeing it, of which
//                           converting strips to RGB565 and waiting on SPI (what a strip's transfer takes beyond
//                           converting the next one beside it), per frame it sent; P of them converted
//                           pixel by pixel for a screen mode or the mouse pointer.
//                           Then the older wall-clock line, averaged over every frame:
//                             perf: update U us, draw D us, idle I us per frame; free internal B, psram B
//                           and the runtime's memory placement
//   heap                    print the used heap blocks by size class, internal and PSRAM, with the largest of each,
//                           then the runtime's pool and table placement (rt_debug_pool), then "heap end"
//   tasks                   print each task: "task NAME core C prio P stack-free B", then "tasks end"
//   prof on|off             sample where the game's core spends its time; off prints "prof ADDR COUNT" per
//                           sampled instruction, then "prof end" (scripts/esp_console.py names the functions)
//   shot                    print the screen: "shot:" and the palette's 16 rgb565 colors, then one line of hex
//                           per row (two pixels per byte, low nibble first), then "shot end"
//   speaker tone HZ         a pure sine instead of the cart's sound; 0 returns to the cart
//   speaker stats           how many times the sound ran dry since boot
//   speaker SHIFT DRIVE     drive the speaker differently while it plays: samples scaled down by 2^SHIFT (0-4),
//                           pin drive strength DRIVE (0-3)
//   carts                   list the cart store: "cart ID GAME OFFSET SIZE" each, then "carts end"
//   install ID GAME SIZE CRC
//                           receive a cart file (scripts/cart_file.py) of SIZE bytes and that CRC-32 into the
//                           store as ID, a cart of the game GAME (its entry's id, which a cart alone is itself):
//                           after "install: ready", the raw bytes; then "install: ..." with the result. A game's
//                           parts go in before its entry, which lists it (scripts/install_game.py)
//   remove GAME             take every cart of a game out of the store
//   run GAME                start the game with this id ("celeste_p8", "libryinth_10_p8") from its entry, from the
//                           menu or in place of the running cart; answers "run: ..." once the main loop picks it up
//   baud RATE               answer "baud: RATE", then talk at that rate until told otherwise or reset; the ROM
//                           always boots at 115200, so the log stays readable there and transfers switch up
// Remote buttons add to the physical ones, so everything that reads input sees them.

#define CONSOLE_UART UART_NUM_0
static const char CONSOLE_BUTTONS[BUTTON_COUNT] = {'l', 'r', 'u', 'd', 'o', 'x', 'p'};

static portMUX_TYPE console_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t console_held;
static uint8_t console_pulse;
static uint16_t console_pulse_polls;
// set by the console task, read by the game's each frame
static volatile FrameTiming console_timing;

// size classes 16, 32 .. 64KB, the last also taking anything larger
#define HEAP_CLASSES 13
#define HEAP_LARGEST 8
typedef struct {
    uint32_t count[HEAP_CLASSES];
    uint32_t bytes[HEAP_CLASSES];
    void* largest[HEAP_LARGEST];
    size_t largest_size[HEAP_LARGEST];
} HeapHistogram;

static bool heap_histogram_block(walker_heap_into_t heap, walker_block_info_t block, void* data) {
    HeapHistogram* h = data;
    if (!block.used) return true;
    uint8_t k = 0;
    while (k < HEAP_CLASSES - 1 && (16u << k) < block.size) k++;
    h->count[k]++;
    h->bytes[k] += block.size;
    for (int i = 0; i < HEAP_LARGEST; i++) {
        if (block.size <= h->largest_size[i]) continue;
        memmove(&h->largest[i + 1], &h->largest[i], (HEAP_LARGEST - 1 - i) * sizeof(void*));
        memmove(&h->largest_size[i + 1], &h->largest_size[i], (HEAP_LARGEST - 1 - i) * sizeof(size_t));
        h->largest[i] = block.ptr;
        h->largest_size[i] = block.size;
        break;
    }
    return true;
}

static void heap_histogram(uint32_t caps, const char* name) {
    // static: the console task's stack is small
    static HeapHistogram h;
    memset(&h, 0, sizeof(h));
    heap_caps_walk(caps, heap_histogram_block, &h);
    for (int k = 0; k < HEAP_CLASSES; k++) {
        if (h.count[k]) printf("heap %s <=%u: %lu blocks, %lu bytes\n", name, 16u << k, (unsigned long)h.count[k], (unsigned long)h.bytes[k]);
    }
    for (int i = 0; i < HEAP_LARGEST && h.largest_size[i]; i++) printf("heap %s largest %p %u\n", name, h.largest[i], (unsigned)h.largest_size[i]);
}

static bool parse_buttons(const char* s, uint8_t* mask) {
    *mask = 0;
    for (; *s && *s != ' '; s++) {
        const char* key = memchr(CONSOLE_BUTTONS, *s, sizeof(CONSOLE_BUTTONS));
        if (key == NULL) return false;
        *mask |= 1 << (key - CONSOLE_BUTTONS);
    }
    return *mask != 0;
}

// The game core's program counter, read from the other core through its trace registers, so sampling neither
// interrupts nor slows the game. Samples are counted per instruction in an open-addressing table: a coarser
// block can hold the end of one function and the start of the next, and the host couldn't tell which was sampled.
_Static_assert(GAME_CORE == 1, "the sampler reads the APP CPU's trace registers");
#define PROF_SLOT_BITS 15
#define PROF_SLOTS (1u << PROF_SLOT_BITS)
typedef struct {
    uint32_t pc;
    uint32_t count;
} ProfBucket;
static ProfBucket* prof_buckets;
static volatile bool prof_running;
static uint32_t prof_samples, prof_lost;

static void prof_record(uint32_t pc) {
    // the product's top bits mix the whole address; its low bits would only see the address's low bits, which code
    // in IRAM, flash and the cart's window has in common
    for (uint32_t i = (pc * 2654435761u) >> (32 - PROF_SLOT_BITS), n = 0; n < PROF_SLOTS; i = (i + 1) % PROF_SLOTS, n++) {
        if (prof_buckets[i].pc == pc || prof_buckets[i].count == 0) {
            prof_buckets[i].pc = pc;
            prof_buckets[i].count++;
            return;
        }
    }
    prof_lost++;
}

static void prof_task(void* arg) {
    while (prof_running) {
        for (int i = 0; i < 200; i++) {
            prof_record(DPORT_REG_READ(DPORT_APP_CPU_RECORD_PDEBUGPC_REG));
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
    DPORT_REG_SET_BIT(DPORT_APP_CPU_RECORD_CTRL_REG, DPORT_APP_CPU_PDEBUG_ENABLE | DPORT_APP_CPU_RECORD_ENABLE);
    prof_running = true;
    xTaskCreatePinnedToCore(prof_task, "prof", 2048, NULL, 1, NULL, SYSTEM_CORE);
}

static void prof_stop() {
    if (!prof_running) return;
    prof_running = false;
    // the sampler finishes its batch and exits
    vTaskDelay(pdMS_TO_TICKS(50));
    DPORT_REG_CLR_BIT(DPORT_APP_CPU_RECORD_CTRL_REG, DPORT_APP_CPU_RECORD_ENABLE);
    printf("prof samples %lu lost %lu\n", (unsigned long)prof_samples, (unsigned long)prof_lost);
    // the cart's symbols are in its own ELF, which scripts/esp_console.py needs named and placed
    CartMapping cart = native_cart_mapping();
    if (cart.id[0]) printf("prof cart %s %lx\n", cart.id, (unsigned long)cart.page_offset);
    for (uint32_t i = 0; i < PROF_SLOTS; i++) {
        if (prof_buckets[i].count) printf("prof %08lx %lu\n", (unsigned long)prof_buckets[i].pc, (unsigned long)prof_buckets[i].count);
    }
    printf("prof end\n");
    free(prof_buckets);
    prof_buckets = NULL;
}

static void console_install(char* args) {
    char* id = strtok(args, " ");
    char* game = strtok(NULL, " ");
    char* size_text = strtok(NULL, " ");
    char* crc_text = strtok(NULL, " ");
    if (id == NULL || game == NULL || size_text == NULL || crc_text == NULL) {
        printf("install: expected ID GAME SIZE CRC\n");
        return;
    }
    uint32_t size = strtoul(size_text, NULL, 10);
    uint32_t crc = strtoul(crc_text, NULL, 16);
    uint8_t* file = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (file == NULL) {
        printf("install: no memory for %lu bytes\n", (unsigned long)size);
        return;
    }
    // the sender waits for this, so no byte arrives before there's somewhere to put it
    printf("install: ready\n");
    uint32_t got = 0;
    while (got < size) {
        int n = uart_read_bytes(CONSOLE_UART, file + got, size - got, pdMS_TO_TICKS(3000));
        if (n <= 0) break;
        got += n;
    }
    if (got < size) {
        printf("install: got %lu of %lu bytes\n", (unsigned long)got, (unsigned long)size);
    } else if (cart_store_crc32(file, size) != crc) {
        printf("install: the file arrived damaged\n");
    } else {
        uint32_t offset;
        CartInstallResult result = cart_store_install(id, game, file, size, &offset);
        if (result == INSTALL_OK) {
            printf("install: %s installed at 0x%lx\n", id, (unsigned long)offset);
        } else {
            printf("install: %s\n", cart_install_result_text(result));
        }
    }
    free(file);
}

static const char* network_state_text(NetworkState state) {
    switch (state) {
        case NETWORK_OFF: return "off";
        case NETWORK_CONNECTING: return "connecting";
        case NETWORK_CONNECTED: return "connected";
        case NETWORK_NO_CREDENTIALS: return "no network set";
        case NETWORK_NOT_FOUND: return "network not found";
        case NETWORK_WRONG_PASSWORD: return "wrong password";
        case NETWORK_NO_ADDRESS: return "no address from DHCP";
        case NETWORK_FAILED: return "couldn't connect";
        case NETWORK_SETUP: return network_setup_saved() ? "setup saved" : "setting up";
    }
    abort();
}

static void console_progress(uint32_t got, uint32_t total) {
    static uint32_t reported;
    // a line per quarter, and a fresh count for each download
    if (got * 4 / total != reported * 4 / total || got < reported) printf("fetch: %lu of %lu\n", (unsigned long)got, (unsigned long)total);
    reported = got;
}

// wifi: status; wifi set SSID PASSWORD (the SSID without spaces; the password is the rest of the line); wifi up;
// wifi down. catalogue URL sets where games come from; catalogue lists it, a line per game and one per cart of it;
// fetch GAME downloads and installs a game.
static bool console_network(char* line) {
    if (strcmp(line, "wifi") == 0) {
        WifiCredentials credentials;
        bool set = network_credentials(&credentials);
        printf("wifi: %s, network %s, address %s, signal %u/3\n", network_state_text(network_state),
               set ? credentials.ssid : "-", network_ip()[0] ? network_ip() : "-", wifi_strength());
        char clock[32];
        time_t now = time(NULL);
        strftime(clock, sizeof(clock), "%Y-%m-%d %H:%M:%S", localtime(&now));
        printf("clock: %s\n", clock);
        return true;
    }
    if (strncmp(line, "wifi set ", 9) == 0) {
        char* ssid = line + 9;
        char* space = strchr(ssid, ' ');
        if (space == NULL) {
            printf("wifi: expected SSID PASSWORD\n");
            return true;
        }
        *space = 0;
        WifiCredentials credentials = {0};
        if (strlen(ssid) >= sizeof(credentials.ssid) || strlen(space + 1) >= sizeof(credentials.password)) {
            printf("wifi: SSID or password too long\n");
            return true;
        }
        strcpy(credentials.ssid, ssid);
        strcpy(credentials.password, space + 1);
        network_credentials_save(&credentials);
        printf("wifi: saved %s\n", credentials.ssid);
        return true;
    }
    if (strcmp(line, "wifi up") == 0) {
        NetworkState state = network_connect(20000);
        printf("wifi: %s %s\n", network_state_text(state), network_ip());
        return true;
    }
    if (strcmp(line, "wifi setup") == 0) {
        network_setup_begin();
        printf("wifi: join %s and open http://192.168.4.1\n", network_setup_name());
        return true;
    }
    if (strcmp(line, "wifi down") == 0) {
        network_disconnect();
        printf("wifi: off\n");
        return true;
    }
    if (strncmp(line, "catalogue ", 10) == 0) {
        if (strlen(line + 10) >= CATALOGUE_URL_MAX) {
            printf("catalogue: URL too long\n");
            return true;
        }
        network_catalogue_url_save(line + 10);
        printf("catalogue: %s\n", line + 10);
        return true;
    }
    if (strcmp(line, "catalogue") == 0 || strncmp(line, "fetch ", 6) == 0) {
        StoreIndex index = catalogue_index();
        if (index.state != STORE_READY) {
            printf("catalogue: can't read the index\n");
            return true;
        }
        bool listing = line[0] == 'c';
        if (listing) printf("catalogue %u games\n", index.count);
        char link[STORE_LINK_MAX + 1];
        strcpy(link, index.first);
        bool found = false;
        // a catalogue whose pages link in a loop would otherwise never end
        for (uint16_t pages = 0; link[0] && !found && pages <= index.count; pages++) {
            StorePage page = catalogue_page(link);
            if (page.state != STORE_READY) {
                printf("catalogue: can't read %s\n", link);
                break;
            }
            for (uint8_t i = 0; i < page.count && !found; i++) {
                const StoreGame* g = &page.games[i];
                if (listing) {
                    printf("catalogue %s %lu %s%s\n", g->id, (unsigned long)g->size, g->name, g->cover ? " (cover)" : "");
                    for (uint8_t k = 0; k < g->cart_count; k++) {
                        const StoreCart* c = &g->carts[k];
                        printf("catalogue   %s %lu %08lx\n", c->id, (unsigned long)c->size, (unsigned long)c->crc32);
                    }
                } else if (strcmp(g->id, line + 6) == 0) {
                    found = true;
                    printf("fetch: %s\n", catalogue_download_text(catalogue_install(g, console_progress)));
                }
            }
            strcpy(link, page.next);
            catalogue_page_free(&page);
        }
        if (listing) printf("catalogue end\n");
        else if (!found) printf("fetch: %s isn't in the catalogue\n", line + 6);
        catalogue_index_free(&index);
        return true;
    }
    return false;
}

static void console_command(char* line) {
    if (console_network(line)) return;
    if (strcmp(line, "carts") == 0) {
        uint32_t count;
        cart_dir_entry* entries = cart_store_entries(&count);
        for (uint32_t i = 0; i < count; i++) {
            printf("cart %.*s %.*s 0x%lx %lu\n", CART_ID_LEN, entries[i].id, CART_ID_LEN, entries[i].game,
                   (unsigned long)entries[i].offset, (unsigned long)entries[i].size);
        }
        free(entries);
        printf("carts end\n");
        return;
    }
    if (strncmp(line, "run ", 4) == 0) {
        switch (handoff_request(line + 4)) {
            case REQUEST_TAKEN: break;
            case REQUEST_BUSY: printf("run: another cart is still waiting to start\n"); break;
            case REQUEST_TOO_LONG: printf("run: game id too long\n"); break;
        }
        return;
    }
    if (strncmp(line, "install ", 8) == 0) {
        console_install(line + 8);
        return;
    }
    if (strncmp(line, "baud ", 5) == 0) {
        uint32_t rate = strtoul(line + 5, NULL, 10);
        if (rate < 9600 || rate > 2000000) {
            printf("console: bad baud rate '%s'\n", line + 5);
            return;
        }
        printf("baud: %lu\n", (unsigned long)rate);
        // the answer leaves at the old rate, so the sender knows when to switch
        fflush(stdout);
        uart_wait_tx_done(CONSOLE_UART, pdMS_TO_TICKS(100));
        ESP_ERROR_CHECK(uart_set_baudrate(CONSOLE_UART, rate));
        return;
    }
    if (strncmp(line, "remove ", 7) == 0) {
        CartRemoveResult result = cart_store_remove_game(line + 7);
        printf("remove: %s\n", result == REMOVE_OK ? "removed" : result == REMOVE_NOT_FOUND ? "no such game" : "writing flash failed");
        return;
    }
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
    if (strcmp(line, "tasks") == 0) {
        // static: the console task's stack is small
        static TaskStatus_t status[32];
        UBaseType_t count = uxTaskGetSystemState(status, 32, NULL);
        for (UBaseType_t i = 0; i < count; i++) {
            BaseType_t core = xTaskGetCoreID(status[i].xHandle);
            printf("task %s core %d prio %u stack-free %lu\n", status[i].pcTaskName, core == tskNO_AFFINITY ? -1 : (int)core,
                   (unsigned)status[i].uxCurrentPriority, (unsigned long)status[i].usStackHighWaterMark);
        }
        printf("tasks end\n");
        return;
    }
    if (strcmp(line, "heap") == 0) {
        heap_histogram(MALLOC_CAP_INTERNAL, "internal");
        heap_histogram(MALLOC_CAP_SPIRAM, "psram");
        rt_debug_pool();
        printf("heap end\n");
        return;
    }
    if (strcmp(line, "perf on") == 0 || strcmp(line, "perf off") == 0) {
        console_timing = line[6] == 'n' ? FRAME_TIMING_ON : FRAME_TIMING_OFF;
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
        // the last frame sent to the panel, as it was flipped; holding the snapshot keeps the next flip from
        // replacing it mid-read, where the live screen would show a frame the cart is still drawing
        xSemaphoreTake(snapshot_free, portMAX_DELAY);
        printf("shot:");
        for (uint8_t i = 0; i < 16; i++) printf(" %04x", palette_snapshot[i]);
        printf("\n");
        for (uint8_t y = 0; y < SCREEN_HEIGHT; y++) {
            for (uint8_t x = 0; x < SCREEN_WIDTH; x += 2) {
                Presentation shown = presentation_snapshot;
                printf("%02x", shown_pixel(frame_snapshot, shown, x, y) | shown_pixel(frame_snapshot, shown, x + 1, y) << 4);
            }
            printf("\n");
        }
        printf("shot end\n");
        xSemaphoreGive(snapshot_free);
        return;
    }
    printf("console: unknown command '%s'\n", line);
}

static void console_task(void* arg) {
    // room for install's two ids, size and CRC
    char line[128];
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
    // room for a cart file's bytes to wait while the console is busy
    ESP_ERROR_CHECK(uart_driver_install(CONSOLE_UART, 8192, 0, 0, NULL, 0));
    // downloads run here, and the HTTP client and the catalogue's parser need the room
    xTaskCreatePinnedToCore(console_task, "console", 6144, NULL, 1, NULL, SYSTEM_CORE);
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

FrameTiming frame_timing(void) {
    return console_timing;
}

// the lines that came before the frame report, still printed for the scripts that read them: wall time averaged
// over every frame, skipped draws included
void debug_console_frame(const FrameWindow* window) {
    uint16_t frames = window->frames;
    // flip() is mostly waiting for the next frame, which is the time left over
    printf("perf: update %lu us, draw %lu us, idle %lu us per frame; free internal %u, psram %u\n",
           (unsigned long)(window->update.wall_us / frames), (unsigned long)(window->draw.wall_us / frames),
           (unsigned long)(window->flip.wall_us / frames),
           heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    printf("placement: largest internal block %u, hot arrays in psram %u, tables internal %u of %u\n",
           heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), rt_debug_hot_external(), rt_debug_tables_internal(),
           rt_debug_tables_used());
}
