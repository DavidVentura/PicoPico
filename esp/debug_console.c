#include <stdatomic.h>
#include <string.h>
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#else
#include "driver/uart.h"
#endif
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_ipc.h"
#include "esp_private/esp_clk.h"
#include "esp_memory_utils.h"
#include "soc/soc.h"
#include "esp_rom_sys.h"
#include "xtensa_context.h"
#include "xtensa/xt_specreg.h"
#include "xtensa_perfmon_access.h"
#if CONFIG_IDF_TARGET_ESP32
#include "soc/dport_reg.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cart_store.h"
#include "frame_report.c"

// Lets a host drive the console over the USB serial port (the board's USB serial chip on UART0, or the chip's own
// USB Serial/JTAG port when that's ESP-IDF's console), one command per line:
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
//                           and the runtime's memory placement. A low-priority task on the system core prints
//                           them, as the UART would hold the game task for as long as they take to send; a window
//                           that ends while the one before is still printing is dropped, and the next report says
//                           so after its lines:
//                             perf dropped N windows before this one
//   counters SEL:MASK SEL:MASK
//                           what the game core's two performance counters count (the Xtensa perfmon's select and
//                           mask, as xt_perf_consts.h numbers them; 4:0x1ff is every instruction stall), set while
//                           perf is off; from then on each perf window adds
//                             counters: SEL:MASK N, SEL:MASK N, cycles C per frame of update and draw
//   heap                    print the used heap blocks by size class, internal and PSRAM, with the largest of each,
//                           then the runtime's pool and table placement (rt_debug_pool) and what its pools and the
//                           heap handed out since the cart started (rt_debug_heap_use), then "heap end"
//   crash                   print what the last panic left in esp/crash_record.c's record, kept across the reboot:
//                             crash boots-since N | reason R | description D | task NAME core C | elf SHA
//                             crash cart ID PAGE_OFFSET ticks T     (only when a cart was loaded)
//                             crash regs pc .. ps .. exccause .. excvaddr .. sar .. lbeg .. lend .. lcount ..
//                             crash a A0..A15
//                             crash backtrace complete|corrupted|continues PC:SP...
//                           then "crash end"; "crash none" when there's no record (scripts/esp_console.py decodes it)
//   tasks                   print each task: "task NAME core C prio P stack-free B", then "tasks end"
//   ping                    answers "pong": scripts/esp_console.py sends it after changing the baud rate, until the
//                           console answers at the new rate
//   prof init               prof on for the next cart's start only: recording begins as the cart before it stops
//                           and ends when its _init returns, and prof off prints it. For a game's start, before
//                           running it; for a load(), before the cart loads.
//   prof on|off             sample where the game's core spends its time; off prints "prof samples N lost L", or
//                           "prof samples none" on a chip without the ESP32's trace registers, where only the call
//                           stacks are sampled, then "prof cart GEN ID OFFSET" for each
//                           cart that ran, mapped OFFSET into its page, then "prof ADDR COUNT GEN" per sampled
//                           instruction, then the sampled call stacks, then "prof end" (scripts/esp_console.py names
//                           the functions; GEN, the cart's load number modulo 256, says whose symbols a cart address
//                           is, as load() maps another cart's code at the same addresses):
//                             prof stacks N lost L
//                             prof stack COUNT END KEEP GEN ADDR...
//                           one line per distinct stack, sorted from the root: the first KEEP frames are the
//                           previous line's first KEEP, then ADDR... the rest towards the interrupted instruction,
//                           which is last; every other ADDR is a call instruction. END is c when the walk reached
//                           the task's first frame, t when it stopped at the depth limit, b when a frame didn't
//                           look like one
//   shot                    print the screen: "shot:" and the palette's 16 rgb565 colors, then one line of hex
//                           per row (two pixels per byte, low nibble first), then "shot end"
//   clock                   print the CPU clock (esp/cpu_clock.c): "clock: menu|game, governed|pinned, running N MHz;
//                           frames at 80 A, 160 B, 240 C" since boot, then "clock switch F->T MHz: ..." for each change
//                           of the clock the game's task made, and "clock oversleep: ..." for how much later than asked
//                           its delay() woke
//   clock 80|160|240|auto   run at that clock all the time, busy or idle, from the next frame; auto goes back to the
//                           menu's 80 MHz and a game's governed clock
//   speaker tone HZ         a pure sine instead of the cart's sound; 0 returns to the cart
//   speaker stats           how many times the sound ran dry since boot
//   speaker SHIFT DRIVE     drive the speaker differently while it plays: samples scaled down by 2^SHIFT (0-4),
//                           pin drive strength DRIVE (0-3); a board with an I2S amplifier takes SHIFT alone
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
//                           always boots at 115200, so the log stays readable there and transfers switch up. Over
//                           USB Serial/JTAG there's no rate to set, so it only answers
// Remote buttons add to the physical ones, so everything that reads input sees them.

#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#define CONSOLE_UART UART_NUM_0
#endif

static int console_read(void* buf, uint32_t len, TickType_t wait) {
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    return usb_serial_jtag_read_bytes(buf, len, wait);
#else
    return uart_read_bytes(CONSOLE_UART, buf, len, wait);
#endif
}

static const char CONSOLE_BUTTONS[BUTTON_COUNT] = {'l', 'r', 'u', 'd', 'o', 'x', 'p'};

static portMUX_TYPE console_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t console_held;
static uint8_t console_pulse;
static uint16_t console_pulse_polls;
// set by the console task, read by the game's each frame
static volatile FrameTiming console_timing;

// What the game core's performance counters count, which task_time() reads with the frame's other clocks. The
// counters are the core's own, so they're programmed from a call on that core.
typedef struct {
    uint8_t select;
    uint16_t mask;
} CounterEvent;
static CounterEvent counter_events[2];
static volatile bool counters_set;

static void counters_program(void* arg) {
    const CounterEvent* events = arg;
    xtensa_perfmon_stop();
    // trace level 15 with kernel counting off counts at every interrupt level, as the frame's cycles do
    for (int i = 0; i < 2; i++) ESP_ERROR_CHECK(xtensa_perfmon_init(i, events[i].select, events[i].mask, 0, 15));
    xtensa_perfmon_start();
}

static bool parse_counter_event(char** p, CounterEvent* event) {
    char* end;
    unsigned long select = strtoul(*p, &end, 0);
    if (end == *p || *end != ':') return false;
    char* mask_start = end + 1;
    unsigned long mask = strtoul(mask_start, &end, 0);
    if (end == mask_start || select > 31 || mask == 0 || mask > 0xffff) return false;
    *event = (CounterEvent){.select = select, .mask = mask};
    *p = end;
    return true;
}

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
// Only the ESP32 has these registers; elsewhere the profiler samples the call stacks alone.
#if CONFIG_IDF_TARGET_ESP32
_Static_assert(GAME_CORE == 1, "the sampler reads the APP CPU's trace registers");
#define PROF_SLOT_BITS 15
#define PROF_SLOTS (1u << PROF_SLOT_BITS)
typedef struct {
    uint32_t pc;
    uint32_t count;
    uint8_t cart;
} ProfBucket;
static ProfBucket* prof_buckets;
static uint32_t prof_samples, prof_lost;
#endif
static volatile bool prof_running;
// what's recorded: everything, or only the next cart's start, before and after which nothing is
typedef enum { PROF_ALL, PROF_BEFORE_START, PROF_STARTING, PROF_FROZEN } ProfWindow;
static volatile ProfWindow prof_window;
// The sampler task, made once when the console starts and woken for each profile: by the time a cart runs, the
// runtime may have taken every block of internal RAM that a task's stack needs.
static TaskHandle_t prof_sampler;
// the task that stopped the sampler, waiting for its last samples
static TaskHandle_t prof_stopper;

// The carts that ran during the profile, as the sampler task saw them mapped; a sample's cart is its generation
// modulo 256, which the dump pairs with these.
#define PROF_CARTS 16
static CartMapping prof_carts[PROF_CARTS];
static uint8_t prof_cart_count;

static void prof_note_cart(void) {
    // the game core may be mapping another cart: a copy whose generation changed under it is left for the next look
    uint32_t before = native_cart_generation;
    CartMapping now = native_cart_mapping();
    if (now.generation != before || now.id[0] == 0) return;
    if (prof_cart_count > 0 && prof_carts[prof_cart_count - 1].generation == now.generation) return;
    if (prof_cart_count == PROF_CARTS) return;
    prof_carts[prof_cart_count++] = now;
}

#if CONFIG_IDF_TARGET_ESP32
static void prof_record(uint32_t pc, uint8_t cart) {
    // the product's top bits mix the whole address; its low bits would only see the address's low bits, which code
    // in IRAM, flash and the cart's window has in common
    for (uint32_t i = ((pc ^ cart) * 2654435761u) >> (32 - PROF_SLOT_BITS), n = 0; n < PROF_SLOTS; i = (i + 1) % PROF_SLOTS, n++) {
        if ((prof_buckets[i].pc == pc && prof_buckets[i].cart == cart) || prof_buckets[i].count == 0) {
            prof_buckets[i].pc = pc;
            prof_buckets[i].cart = cart;
            prof_buckets[i].count++;
            return;
        }
    }
    prof_lost++;
}
#endif

// The game core's call stacks, from a timer interrupt on that core: its PC read from the other core can't say who
// called what. The interrupt runs at level 3, above the tick and the other level-1 interrupts, so it also catches
// their handlers; critical sections mask it, and those samples land just after the section. Level 3 still runs C
// handlers, where 4 and up would need assembly. It isn't an IRAM interrupt, so it stays masked while the flash
// cache is off, which is also when its PSRAM buffer can't be reached.
#if !CONFIG_FREERTOS_INTERRUPT_BACKTRACE
#error "the stack sampler finds the interrupted context in EXCSAVE_3, which the vectors only keep for interrupt backtraces"
#endif
#if CONFIG_FREERTOS_CORETIMER_1
#error "the stack sampler's timer is CCOMPARE1, which FreeRTOS takes for its tick"
#endif
#define PROF_STACK_HZ 1000
#define PROF_STACK_DEPTH 32
// a record per sample: a header word, then the stack's PCs from the interrupted instruction outwards; 1 MB holds
// about ten seconds of the deepest stacks
#define PROF_STACK_WORDS (256 * 1024)
#define PROF_STACK_DEPTH_MASK 0xff
#define PROF_STACK_TRUNCATED 0x100
#define PROF_STACK_BROKEN 0x200
// the cart generation, modulo 256, in a record's header
#define PROF_STACK_CART_SHIFT 16
// The interrupt writes its records to a ring in internal RAM, which the sampler task on the other core moves to
// PSRAM: written straight to PSRAM, each record's cache misses were the larger part of the interrupt's time. The
// sampler task drains it every batch and tick, about every 20 ms, which at 1 kHz is 20 records of at most
// 1 + PROF_STACK_DEPTH words.
#define PROF_RING_WORDS 1024
_Static_assert((PROF_RING_WORDS & (PROF_RING_WORDS - 1)) == 0, "ring positions wrap by masking");
// Taken once, when the console starts: by the time a profile is asked for, a cart's tables have the internal RAM.
// On the ESP32 it is IRAM the code leaves over, which only 32-bit accesses reach, so carts never wanted it; the
// runtime takes most of the IRAM, so the ring is the smallest that holds a drain's worth with room to spare.
#if CONFIG_IDF_TARGET_ESP32
#define PROF_RING_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_EXEC | MALLOC_CAP_32BIT)
#else
#define PROF_RING_CAPS MALLOC_CAP_INTERNAL
#endif
static uint32_t* prof_ring;
// free-running word counts: the interrupt only moves the head, the sampler task only the tail
static volatile uint32_t prof_ring_head, prof_ring_tail;
static uint32_t prof_ring_lost;
static uint32_t* prof_stacks;
static uint32_t prof_stack_used, prof_stack_samples, prof_stack_lost;
static uint32_t prof_stack_period, prof_stack_rng;
static intr_handle_t prof_stack_intr;

static void IRAM_ATTR prof_stack_tick(void* arg) {
    uint32_t r = prof_stack_rng;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    prof_stack_rng = r;
    // a period spread around its mean keeps the samples from locking onto the tick, the frame pacing or anything
    // else that runs off the same clock; writing CCOMPARE1 also acknowledges the interrupt
    uint32_t next = esp_cpu_get_cycle_count() + prof_stack_period / 2 + (uint32_t)(((uint64_t)r * prof_stack_period) >> 32);
    __asm__ volatile("wsr %0, %1\n rsync" ::"r"(next), "i"(XT_REG_CCOMPARE_1));
    if (prof_window == PROF_FROZEN || prof_window == PROF_BEFORE_START) return;
    uint32_t head = prof_ring_head;
    if (head - prof_ring_tail + 1 + PROF_STACK_DEPTH > PROF_RING_WORDS) {
        prof_ring_lost++;
        return;
    }
    // the level-3 vector leaves the interrupted context's frame here, on that context's own stack, after
    // spilling its register windows there, so every caller's return address and stack pointer is in memory
    const XtExcFrame* frame;
    __asm__ volatile("rsr %0, %1" : "=r"(frame) : "i"(XT_REG_EXCSAVE_3));
    prof_ring[(head + 1) % PROF_RING_WORDS] = frame->pc;
    uint32_t depth = 1, end = 0;
    // the walk esp_backtrace_get_next_frame makes, without its call and out-of-line esp_ptr_executable per frame,
    // which cost more than the walk itself. Below each stack pointer, the spilled base save area holds the
    // caller's return address and stack pointer. A task's first frame returns to 0; an interrupted handler's
    // chain goes on through its dispatcher, which the vectors make look like a call from the instruction the
    // interrupt stopped, into that stack.
    uint32_t sp = frame->a1, ret = frame->a0;
    while (ret != 0) {
        if (depth == PROF_STACK_DEPTH) {
            end = PROF_STACK_TRUNCATED;
            break;
        }
        // the top two bits are the caller's window size; the call instruction ends just before the return address
        uint32_t pc = ((ret & 0x3fffffff) | 0x40000000) - 3;
        bool code = (pc >= SOC_IROM_LOW && pc < SOC_IROM_HIGH) || (pc >= SOC_IRAM_LOW && pc < SOC_IRAM_HIGH) ||
                    (pc >= SOC_IROM_MASK_LOW && pc < SOC_IROM_MASK_HIGH);
        // reading only below a stack pointer that is in internal RAM keeps a bad frame from faulting
        if (!code || !esp_stack_ptr_is_sane(sp)) {
            end = PROF_STACK_BROKEN;
            break;
        }
        prof_ring[(head + 1 + depth++) % PROF_RING_WORDS] = pc;
        ret = ((const uint32_t*)sp)[-4];
        sp = ((const uint32_t*)sp)[-3];
    }
    prof_ring[head % PROF_RING_WORDS] = depth | end | (native_cart_generation & 0xff) << PROF_STACK_CART_SHIFT;
    // the record is in memory before the sampler task can see it
    __asm__ volatile("memw" ::: "memory");
    prof_ring_head = head + 1 + depth;
}

static void prof_stack_drain() {
    uint32_t tail = prof_ring_tail;
    uint32_t head = prof_ring_head;
    __asm__ volatile("memw" ::: "memory");
    while (tail != head) {
        uint32_t words = 1 + (prof_ring[tail % PROF_RING_WORDS] & PROF_STACK_DEPTH_MASK);
        if (prof_stack_used + words > PROF_STACK_WORDS) {
            prof_stack_lost++;
        } else {
            for (uint32_t k = 0; k < words; k++) prof_stacks[prof_stack_used + k] = prof_ring[(tail + k) % PROF_RING_WORDS];
            prof_stack_used += words;
            prof_stack_samples++;
        }
        tail += words;
    }
    // the records are copied before the interrupt can write over them
    __asm__ volatile("memw" ::: "memory");
    prof_ring_tail = tail;
}

static void prof_task(void* arg) {
    while (true) {
        // prof_start's go
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (prof_running) {
#if CONFIG_IDF_TARGET_ESP32
            for (int i = 0; i < 200 && (prof_window == PROF_ALL || prof_window == PROF_STARTING); i++) {
                prof_record(DPORT_REG_READ(DPORT_APP_CPU_RECORD_PDEBUGPC_REG), native_cart_generation);
                prof_samples++;
                esp_rom_delay_us(50);
            }
#endif
            prof_stack_drain();
            prof_note_cart();
            // the other tasks on this core, and its idle task, get their turn
            vTaskDelay(1);
        }
        // prof_stop has taken the interrupt off the game core by now
        prof_stack_drain();
        xTaskNotifyGive(prof_stopper);
    }
}


// the interrupt is allocated on, and freed from, the core that calls these
#if CONFIG_ESP_IPC_USES_CALLERS_PRIORITY
#error "the game core's IPC task would run these at the console's priority, below the game's, which never blocks while it runs over its frame budget, so the console would wait on it forever"
#endif
static void prof_stack_attach(void* arg) {
    __asm__ volatile("wsr %0, %1\n rsync" ::"r"(esp_cpu_get_cycle_count() + prof_stack_period), "i"(XT_REG_CCOMPARE_1));
    ESP_ERROR_CHECK(esp_intr_alloc(ETS_INTERNAL_TIMER1_INTR_SOURCE, ESP_INTR_FLAG_LEVEL3, prof_stack_tick, NULL, &prof_stack_intr));
}

static void prof_stack_detach(void* arg) {
    ESP_ERROR_CHECK(esp_intr_free(prof_stack_intr));
}

// root first, so that stacks sharing callers sort together and each line repeats little of the one before it
static int prof_stack_compare(const void* a, const void* b) {
    const uint32_t* x = &prof_stacks[*(const uint32_t*)a];
    const uint32_t* y = &prof_stacks[*(const uint32_t*)b];
    uint32_t dx = x[0] & PROF_STACK_DEPTH_MASK, dy = y[0] & PROF_STACK_DEPTH_MASK;
    for (uint32_t i = 0; i < dx && i < dy; i++) {
        if (x[dx - i] != y[dy - i]) return x[dx - i] < y[dy - i] ? -1 : 1;
    }
    if (x[0] != y[0]) return x[0] < y[0] ? -1 : 1;
    return 0;
}

static void prof_stack_print() {
    printf("prof stacks %lu lost %lu\n", (unsigned long)prof_stack_samples, (unsigned long)(prof_ring_lost + prof_stack_lost));
    if (prof_stack_samples == 0) return;
    uint32_t* order = heap_caps_malloc(prof_stack_samples * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    if (order == NULL) {
        printf("console: no memory to sort the stacks\n");
        return;
    }
    for (uint32_t i = 0, offset = 0; i < prof_stack_samples; i++) {
        order[i] = offset;
        offset += 1 + (prof_stacks[offset] & PROF_STACK_DEPTH_MASK);
    }
    qsort(order, prof_stack_samples, sizeof(uint32_t), prof_stack_compare);
    // static: the console task's stack is small
    static char line[32 + 9 * PROF_STACK_DEPTH];
    const uint32_t* previous = NULL;
    for (uint32_t i = 0; i < prof_stack_samples;) {
        uint32_t run = 1;
        while (i + run < prof_stack_samples && prof_stack_compare(&order[i], &order[i + run]) == 0) run++;
        const uint32_t* stack = &prof_stacks[order[i]];
        uint32_t depth = stack[0] & PROF_STACK_DEPTH_MASK;
        uint32_t keep = 0;
        if (previous != NULL) {
            uint32_t previous_depth = previous[0] & PROF_STACK_DEPTH_MASK;
            while (keep < depth && keep < previous_depth && stack[depth - keep] == previous[previous_depth - keep]) keep++;
        }
        char end = stack[0] & PROF_STACK_TRUNCATED ? 't' : stack[0] & PROF_STACK_BROKEN ? 'b' : 'c';
        int n = sprintf(line, "prof stack %lu %c %lu %lu", (unsigned long)run, end, (unsigned long)keep,
                        (unsigned long)(stack[0] >> PROF_STACK_CART_SHIFT & 0xff));
        for (uint32_t k = depth - keep; k >= 1; k--) n += sprintf(line + n, " %08lx", (unsigned long)stack[k]);
        printf("%s\n", line);
        previous = stack;
        i += run;
    }
    free(order);
}

static void prof_start() {
    if (prof_running) return;
    // samples go to PSRAM: they are written far less often than the game touches internal RAM
#if CONFIG_IDF_TARGET_ESP32
    prof_buckets = heap_caps_calloc(PROF_SLOTS, sizeof(ProfBucket), MALLOC_CAP_SPIRAM);
#endif
    prof_stacks = heap_caps_malloc(PROF_STACK_WORDS * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
#if CONFIG_IDF_TARGET_ESP32
    if (prof_buckets == NULL || prof_stacks == NULL) {
        printf("console: no memory for profiling\n");
        free(prof_buckets);
        free(prof_stacks);
        prof_buckets = NULL;
        prof_stacks = NULL;
        return;
    }
    prof_samples = prof_lost = 0;
#else
    if (prof_stacks == NULL) {
        printf("console: no memory for profiling\n");
        return;
    }
    printf("prof: this chip has no trace registers to read the game core's PC from, so only call stacks are sampled\n");
#endif
    prof_stack_used = prof_stack_samples = prof_stack_lost = 0;
    prof_ring_head = prof_ring_tail = prof_ring_lost = 0;
    prof_cart_count = 0;
    prof_note_cart();
    prof_stack_period = esp_rom_get_cpu_ticks_per_us() * (1000000 / PROF_STACK_HZ);
    prof_stack_rng = esp_cpu_get_cycle_count() | 1;
#if CONFIG_IDF_TARGET_ESP32
    DPORT_REG_SET_BIT(DPORT_APP_CPU_RECORD_CTRL_REG, DPORT_APP_CPU_PDEBUG_ENABLE | DPORT_APP_CPU_RECORD_ENABLE);
#endif
    prof_running = true;
    xTaskNotifyGive(prof_sampler);
    ESP_ERROR_CHECK(esp_ipc_call_blocking(GAME_CORE, prof_stack_attach, NULL));
}

static void prof_stop() {
    if (!prof_running) return;
    ESP_ERROR_CHECK(esp_ipc_call_blocking(GAME_CORE, prof_stack_detach, NULL));
    prof_stopper = xTaskGetCurrentTaskHandle();
    prof_running = false;
    // the sampler finishes its batch and exits
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#if CONFIG_IDF_TARGET_ESP32
    DPORT_REG_CLR_BIT(DPORT_APP_CPU_RECORD_CTRL_REG, DPORT_APP_CPU_RECORD_ENABLE);
    printf("prof samples %lu lost %lu\n", (unsigned long)prof_samples, (unsigned long)prof_lost);
#else
    printf("prof samples none\n");
#endif
    // each cart's symbols are in its own ELF, which scripts/esp_console.py needs named and placed
    for (uint8_t i = 0; i < prof_cart_count; i++) {
        printf("prof cart %lu %s %lx\n", (unsigned long)(prof_carts[i].generation & 0xff), prof_carts[i].id,
               (unsigned long)prof_carts[i].page_offset);
    }
#if CONFIG_IDF_TARGET_ESP32
    for (uint32_t i = 0; i < PROF_SLOTS; i++) {
        if (prof_buckets[i].count) {
            printf("prof %08lx %lu %u\n", (unsigned long)prof_buckets[i].pc, (unsigned long)prof_buckets[i].count,
                   prof_buckets[i].cart);
        }
    }
#endif
    prof_stack_print();
    printf("prof end\n");
#if CONFIG_IDF_TARGET_ESP32
    free(prof_buckets);
    prof_buckets = NULL;
#endif
    free(prof_stacks);
    prof_stacks = NULL;
}

void profile_cart_starting(void) {
    if (prof_window == PROF_BEFORE_START) prof_window = PROF_STARTING;
}

void profile_cart_started(void) {
    if (prof_window != PROF_STARTING) return;
    prof_window = PROF_FROZEN;
    printf("prof: stopped recording at the end of _init\n");
}

// what install receives before it acknowledges; scripts/esp_console.py sends the same
#define INSTALL_CHUNK 4096
_Static_assert(INSTALL_CHUNK <= 8192, "a chunk fits in the console driver's receive buffer");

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
    // A chunk at a time, each acknowledged before the sender goes on, so the driver's buffer never holds more than
    // one: there's no flow control on the wires, and a stream that outran this task would lose bytes.
    uint32_t got = 0;
    while (got < size) {
        uint32_t chunk_end = MIN(got + INSTALL_CHUNK, size);
        while (got < chunk_end) {
            int n = console_read(file + got, chunk_end - got, pdMS_TO_TICKS(3000));
            if (n <= 0) break;
            got += n;
        }
        if (got < chunk_end) break;
        printf("install: have %lu\n", (unsigned long)got);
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
        NetworkSetup setup = network_setup_begin();
        printf("wifi: join %s and open http://%s\n", setup.network, setup.page);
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
        return true;
    }
    return false;
}

static void console_command(char* line) {
    if (console_network(line)) return;
    if (strcmp(line, "carts") == 0) {
        uint32_t count;
        uint32_t* offsets = cart_store_offsets(&count);
        for (uint32_t i = 0; i < count; i++) {
            cart_preamble preamble;
            cart_store_preamble(offsets[i], &preamble);
            printf("cart %.*s %.*s 0x%lx %lu\n", CART_ID_LEN, preamble.id, CART_ID_LEN, preamble.game,
                   (unsigned long)offsets[i], (unsigned long)preamble.size);
        }
        free(offsets);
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
    if (strcmp(line, "ping") == 0) {
        printf("pong\n");
        return;
    }
    if (strncmp(line, "baud ", 5) == 0) {
        uint32_t rate = strtoul(line + 5, NULL, 10);
        if (rate < 9600 || rate > 2000000) {
            printf("console: bad baud rate '%s'\n", line + 5);
            return;
        }
        printf("baud: %lu\n", (unsigned long)rate);
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
        // the answer leaves at the old rate, so the sender knows when to switch
        fflush(stdout);
        uart_wait_tx_done(CONSOLE_UART, pdMS_TO_TICKS(100));
        ESP_ERROR_CHECK(uart_set_baudrate(CONSOLE_UART, rate));
        // what arrived while the two ends were at different rates is garbage; the sender pings at the new rate
        // until it's answered, which is when both have switched
        uart_flush_input(CONSOLE_UART);
#endif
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
    if (strcmp(line, "crash") == 0) {
        crash_record_print();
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
        rt_debug_heap_use();
        printf("heap end\n");
        return;
    }
    if (strncmp(line, "counters ", 9) == 0) {
        char* p = line + 9;
        CounterEvent events[2];
        bool parsed = parse_counter_event(&p, &events[0]) && *p++ == ' ' && parse_counter_event(&p, &events[1]) && *p == '\0';
        if (!parsed) {
            printf("console: bad counters in '%s', want SEL:MASK SEL:MASK\n", line);
            return;
        }
        // a window spanning the change would difference counts from before and after it
        if (console_timing == FRAME_TIMING_ON) {
            printf("console: counters change while perf is off\n");
            return;
        }
        ESP_ERROR_CHECK(esp_ipc_call_blocking(GAME_CORE, counters_program, events));
        memcpy(counter_events, events, sizeof(events));
        counters_set = true;
        printf("counters: %u:0x%x %u:0x%x\n", events[0].select, events[0].mask, events[1].select, events[1].mask);
        return;
    }
    if (strcmp(line, "perf on") == 0 || strcmp(line, "perf off") == 0) {
        console_timing = line[6] == 'n' ? FRAME_TIMING_ON : FRAME_TIMING_OFF;
        return;
    }
    if (strcmp(line, "prof on") == 0 || strcmp(line, "prof init") == 0) {
        // one already running keeps its window: esp_console.py's profile sends prof on before prof off
        if (prof_running) return;
        prof_window = line[5] == 'i' ? PROF_BEFORE_START : PROF_ALL;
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
    if (strcmp(line, "clock") == 0) {
        ClockStats stats = cpu_clock_stats();
        printf("clock: %s, %s, running %u MHz; frames at 80 %lu, 160 %lu, 240 %lu\n",
               stats.use == CPU_CLOCK_GAME ? "game" : "menu", stats.mode == CLOCK_PINNED ? "pinned" : "governed",
               CLOCK_MHZ[stats.running], (unsigned long)stats.frames[CLOCK_80], (unsigned long)stats.frames[CLOCK_160],
               (unsigned long)stats.frames[CLOCK_240]);
        for (ClockLevel from = CLOCK_80; from < CLOCK_LEVELS; from++) {
            for (ClockLevel to = CLOCK_80; to < CLOCK_LEVELS; to++) {
                ClockTimings t = stats.switches[from][to];
                if (t.count == 0) continue;
                printf("clock switch %u->%u MHz: %lu times, min %lu us, mean %lu us, max %lu us\n", CLOCK_MHZ[from],
                       CLOCK_MHZ[to], (unsigned long)t.count, (unsigned long)t.min_us,
                       (unsigned long)(t.total_us / t.count), (unsigned long)t.max_us);
            }
        }
        ClockTimings o = stats.oversleep;
        printf("clock oversleep: %lu sleeps, mean %lu us, max %lu us\n", (unsigned long)o.count,
               (unsigned long)(o.count == 0 ? 0 : o.total_us / o.count), (unsigned long)o.max_us);
        return;
    }
    if (strncmp(line, "clock ", 6) == 0) {
        const char* arg = line + 6;
        if (strcmp(arg, "auto") == 0) {
            cpu_clock_request((ClockRequest){.mode = CLOCK_GOVERNED});
            printf("clock: governed\n");
            return;
        }
        for (ClockLevel level = CLOCK_80; level < CLOCK_LEVELS; level++) {
            char mhz[6];
            snprintf(mhz, sizeof(mhz), "%u", CLOCK_MHZ[level]);
            if (strcmp(arg, mhz) != 0) continue;
            cpu_clock_request((ClockRequest){.mode = CLOCK_PINNED, .pinned = level});
            printf("clock: pinned at %u MHz\n", CLOCK_MHZ[level]);
            return;
        }
        printf("console: bad clock '%s'\n", arg);
        return;
    }
    if (strcmp(line, "speaker stats") == 0) {
        printf("speaker: %lu underruns\n", (unsigned long)speaker_underruns);
        return;
    }
    if (strncmp(line, "speaker ", 8) == 0) {
        char* p = line + 8;
        unsigned long shift = strtoul(p, &p, 10);
#if CONFIG_AUDIO_PDM_SPEAKER
        unsigned long drive = strtoul(p, &p, 10);
        if (shift > 4 || drive > 3 || *p != '\0') {
            printf("console: bad speaker settings in '%s'\n", line);
            return;
        }
        speaker_tune((SpeakerTuning){.shift = shift, .drive = drive});
        printf("speaker: shift %lu drive %lu\n", shift, drive);
#else
        if (shift > 4 || *p != '\0') {
            printf("console: bad speaker settings in '%s'; an amplifier takes only SHIFT, it has no pin drive\n", line);
            return;
        }
        speaker_tune((SpeakerTuning){.shift = shift});
        printf("speaker: shift %lu\n", shift);
#endif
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
                const Presentation* shown = &presentation_snapshot;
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
        if (console_read(&c, 1, portMAX_DELAY) != 1) continue;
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

// A finished perf window on its way from the game task to the one printing it, with what its lines read of the
// runtime, which only the game task may look at. While one waits, the game task drops the windows after it rather
// than wait for the UART.
typedef struct {
    FrameWindow window;
    size_t free_internal;
    size_t free_psram;
    size_t largest_internal;
    uint8_t hot_external;
    uint16_t tables_internal;
    uint16_t tables_used;
    // what the counters counted over the window, which the console may change once perf is off
    bool counters_set;
    CounterEvent counter_events[2];
    // windows the game task dropped since the report before
    uint32_t dropped;
} PerfReport;

static PerfReport perf_report;
// set by the game task once perf_report is whole, cleared by perf_report_task once it's printed it
static atomic_bool perf_report_waiting;
static uint32_t perf_reports_dropped;
static TaskHandle_t perf_printer;

// on the game task: hands the window over, without waiting
void debug_console_frame(const FrameWindow* window) {
    if (atomic_load_explicit(&perf_report_waiting, memory_order_acquire)) {
        perf_reports_dropped++;
        return;
    }
    perf_report = (PerfReport){
        .window = *window,
        .free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        .free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
        // the walk holds the heap's lock with interrupts off: here it holds up only this task, where on the system
        // core it would hold up the display's and the sound's interrupts and the game's allocations besides
        .largest_internal = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
        .hot_external = rt_debug_hot_external(),
        .tables_internal = rt_debug_tables_internal(),
        .tables_used = rt_debug_tables_used(),
        .counters_set = counters_set,
        .counter_events = {counter_events[0], counter_events[1]},
        .dropped = perf_reports_dropped,
    };
    perf_reports_dropped = 0;
    atomic_store_explicit(&perf_report_waiting, true, memory_order_release);
    xTaskNotifyGive(perf_printer);
}

// After src/frame_report.c's lines, the lines that came before them, still printed for the scripts that read them:
// wall time averaged over every frame, skipped draws included
static void perf_report_print(const PerfReport* report) {
    // static: the task's stack is small
    static char lines[640];
    const FrameWindow* window = &report->window;
    frame_window_format(window, lines, sizeof(lines));
    fputs(lines, stdout);
    uint16_t frames = window->frames;
    // flip() is mostly waiting for the next frame, which is the time left over
    printf("perf: update %lu us, draw %lu us, idle %lu us per frame; free internal %u, psram %u\n",
           (unsigned long)(window->update.wall_us / frames), (unsigned long)(window->draw.wall_us / frames),
           (unsigned long)(window->flip.wall_us / frames), report->free_internal, report->free_psram);
    printf("placement: largest internal block %u, hot arrays in psram %u, tables internal %u of %u\n",
           report->largest_internal, report->hot_external, report->tables_internal, report->tables_used);
    if (report->counters_set) {
        const CounterEvent* events = report->counter_events;
        uint64_t counts[2] = {window->update.events[0] + window->draw.events[0], window->update.events[1] + window->draw.events[1]};
        printf("counters: %u:0x%x %llu, %u:0x%x %llu, cycles %llu per frame of update and draw\n",
               events[0].select, events[0].mask, (unsigned long long)(counts[0] / frames),
               events[1].select, events[1].mask, (unsigned long long)(counts[1] / frames),
               (unsigned long long)((window->update.cycles + window->draw.cycles) / frames));
    }
    if (report->dropped > 0) printf("perf dropped %lu windows before this one\n", (unsigned long)report->dropped);
}

static void perf_report_task(void* arg) {
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // the game task notifies only once it has filled the report, and fills it only while none waits
        assert(atomic_load_explicit(&perf_report_waiting, memory_order_acquire));
        perf_report_print(&perf_report);
        atomic_store_explicit(&perf_report_waiting, false, memory_order_release);
    }
}

void debug_console_start() {
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    // room for a cart file's bytes to wait while the console is busy; USB holds back what doesn't fit until the
    // host is asked for it, so unlike the UART's wires it loses nothing while flash operations hold the interrupt off
    usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 1024, .rx_buffer_size = 8192};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    // the driver now owns the port's FIFOs, so output goes through it too
    usb_serial_jtag_vfs_use_driver();
#else
    // the driver makes reads block; output keeps going through the same UART
    // room for a cart file's bytes to wait while the console is busy. The interrupt runs from IRAM, so flash
    // operations, which turn the flash cache off, don't hold it off: at 921600 baud the UART's 128-byte FIFO
    // overflows within 1.4 ms, and a cart sent while the menu reads a label from flash would lose bytes.
    ESP_ERROR_CHECK(uart_driver_install(CONSOLE_UART, 8192, 0, 0, NULL, ESP_INTR_FLAG_IRAM));
    // With esp_pm on, the console UART is left clocked from the 1 MHz REF_TICK, which can't make the transfer
    // rates; the APB clock can, and it stays at 80 MHz as the CPU clock changes (esp/cpu_clock.c)
    const uart_config_t console_uart = {.baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                                        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                                        .source_clk = UART_SCLK_APB};
    // what boot printed is still going out, and would at a changed clock
    ESP_ERROR_CHECK(uart_wait_tx_done(CONSOLE_UART, portMAX_DELAY));
    ESP_ERROR_CHECK(uart_param_config(CONSOLE_UART, &console_uart));
#endif
    prof_ring = heap_caps_malloc(PROF_RING_WORDS * sizeof(uint32_t), PROF_RING_CAPS);
    if (prof_ring == NULL) abort();
    // the lowest priority, so the busy wait of printing to the UART only ever takes time nothing else wants
    if (xTaskCreatePinnedToCore(perf_report_task, "perf", 3072, NULL, tskIDLE_PRIORITY, &perf_printer, SYSTEM_CORE) != pdPASS) abort();
    // before the console, which wakes it
    if (xTaskCreatePinnedToCore(prof_task, "prof", 2048, NULL, 1, &prof_sampler, SYSTEM_CORE) != pdPASS) abort();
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
