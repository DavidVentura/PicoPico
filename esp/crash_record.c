// What a panic leaves behind for after the reboot: the panic handler's own report goes to the serial port only, and
// nobody is usually listening when a game crashes. The record lives in RTC slow memory, which a software reset
// keeps and nothing at boot clears; power loss does lose it, and the magic and CRC tell garbage from a record.
// The panic path fills it, so a running game pays nothing for it.
#include "esp_app_desc.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_memory_utils.h"
#include "esp_private/panic_internal.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "xtensa_context.h"
#include "native_cart.h"

#define CRASH_MAGIC 0x43525348
#define CRASH_TEXT_MAX 160
#define CRASH_BACKTRACE_MAX 32
#define CRASH_ELF_SHA_LEN 16

typedef enum { BACKTRACE_COMPLETE, BACKTRACE_CORRUPTED, BACKTRACE_CONTINUES } BacktraceEnd;

typedef struct {
    uint32_t pc;
    uint32_t sp;
} CrashFrame;

typedef struct {
    // the exception's name, or for abort() and failed asserts what they said
    char reason[CRASH_TEXT_MAX + 1];
    char description[CRASH_TEXT_MAX + 1];
    char task[configMAX_TASK_NAME_LEN];
    uint8_t core;
    // which firmware the addresses belong to, as the panic handler's "ELF file SHA256" names it
    char elf_sha[CRASH_ELF_SHA_LEN + 1];
    // the exception frame: what the handler's register dump shows
    uint32_t pc, ps, exccause, excvaddr, sar, lbeg, lend, lcount;
    uint32_t a[16];
    CrashFrame backtrace[CRASH_BACKTRACE_MAX];
    uint8_t depth;
    BacktraceEnd end;
    // empty id when no cart was loaded; cart addresses are in its ELF, lower by its page offset
    CartMapping cart;
    // how long the cart had run, in sixtieths of a second of its time()
    uint32_t cart_ticks;
} CrashReport;

typedef struct {
    uint32_t magic;
    uint32_t crc;
    // boots since the crash, the one right after it being 1
    uint32_t boots;
    CrashReport report;
} CrashRecord;

static RTC_NOINIT_ATTR CrashRecord crash_record;

static uint32_t crash_record_crc(void) {
    return esp_rom_crc32_le(0, (const uint8_t*)&crash_record.boots,
                            sizeof(crash_record) - offsetof(CrashRecord, boots));
}

static bool crash_record_valid(void) {
    return crash_record.magic == CRASH_MAGIC && crash_record.crc == crash_record_crc();
}

static void crash_text(char* dst, const char* src) {
    size_t i = 0;
    for (; src != NULL && src[i] != '\0' && i < CRASH_TEXT_MAX; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static void crash_backtrace(CrashReport* report, const XtExcFrame* frame) {
    esp_backtrace_frame_t walk = {.pc = frame->pc, .sp = frame->a1, .next_pc = frame->a0, .exc_frame = (void*)frame};
    report->backtrace[0] = (CrashFrame){esp_cpu_process_stack_pc(walk.pc), walk.sp};
    report->depth = 1;
    // as esp_backtrace_print_from_frame walks it; an InstrFetchProhibited's first PC is the bad one it jumped to
    bool corrupted = !(esp_stack_ptr_is_sane(walk.sp) &&
                       (esp_ptr_executable((void*)esp_cpu_process_stack_pc(walk.pc)) ||
                        frame->exccause == EXCCAUSE_INSTR_PROHIBITED));
    while (!corrupted && walk.next_pc != 0 && report->depth < CRASH_BACKTRACE_MAX) {
        corrupted = !esp_backtrace_get_next_frame(&walk);
        report->backtrace[report->depth++] = (CrashFrame){esp_cpu_process_stack_pc(walk.pc), walk.sp};
    }
    report->end = corrupted ? BACKTRACE_CORRUPTED : walk.next_pc != 0 ? BACKTRACE_CONTINUES : BACKTRACE_COMPLETE;
}

extern bool g_panic_abort;
extern char* g_panic_abort_details;
void __real_esp_panic_handler(panic_info_t* info);

// linked in place of ESP-IDF's esp_panic_handler (-Wl,--wrap), which then prints and reboots as before
void __wrap_esp_panic_handler(panic_info_t* info) {
    CrashReport* report = &crash_record.report;
    memset(report, 0, sizeof(*report));
    crash_text(report->reason, g_panic_abort ? g_panic_abort_details : info->reason);
    crash_text(report->description, g_panic_abort ? NULL : info->description);
    TaskHandle_t task = xTaskGetCurrentTaskHandleForCore(info->core);
    if (task != NULL) strlcpy(report->task, pcTaskGetName(task), sizeof(report->task));
    report->core = info->core;
    esp_app_get_elf_sha256(report->elf_sha, sizeof(report->elf_sha));
    const XtExcFrame* frame = info->frame;
    report->pc = frame->pc;
    report->ps = frame->ps;
    report->exccause = frame->exccause;
    report->excvaddr = frame->excvaddr;
    report->sar = frame->sar;
    report->lbeg = frame->lbeg;
    report->lend = frame->lend;
    report->lcount = frame->lcount;
    memcpy(report->a, &frame->a0, sizeof(report->a));
    crash_backtrace(report, frame);
    report->cart = native_cart_mapping();
    report->cart_ticks = cart_clock.ticks;
    crash_record.boots = 0;
    crash_record.magic = CRASH_MAGIC;
    crash_record.crc = crash_record_crc();
    __real_esp_panic_handler(info);
}

static bool crash_reset(esp_reset_reason_t reason) {
    return reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
}

// once a boot, before anything can crash again
void crash_record_boot(void) {
    if (!crash_record_valid()) return;
    crash_record.boots++;
    crash_record.crc = crash_record_crc();
    if (crash_record.boots != 1 || !crash_reset(esp_reset_reason())) return;
    const CrashReport* report = &crash_record.report;
    printf("last run crashed: %s in %s (%s); the debug console's crash command prints it\n",
           report->cart.id[0] ? report->cart.id : "no cart", report->task, report->reason);
}

static const char* const BACKTRACE_END_NAMES[] = {"complete", "corrupted", "continues"};

void crash_record_print(void) {
    if (!crash_record_valid()) {
        printf("crash none\n");
        printf("crash end\n");
        return;
    }
    const CrashReport* r = &crash_record.report;
    printf("crash boots-since %lu\n", (unsigned long)crash_record.boots);
    printf("crash reason %s\n", r->reason);
    printf("crash description %s\n", r->description);
    printf("crash task %s core %u\n", r->task, r->core);
    printf("crash elf %s\n", r->elf_sha);
    if (r->cart.id[0]) {
        printf("crash cart %s %lx ticks %lu\n", r->cart.id, (unsigned long)r->cart.page_offset,
               (unsigned long)r->cart_ticks);
    }
    printf("crash regs pc %08lx ps %08lx exccause %lu excvaddr %08lx sar %08lx lbeg %08lx lend %08lx lcount %08lx\n",
           (unsigned long)r->pc, (unsigned long)r->ps, (unsigned long)r->exccause, (unsigned long)r->excvaddr,
           (unsigned long)r->sar, (unsigned long)r->lbeg, (unsigned long)r->lend, (unsigned long)r->lcount);
    printf("crash a");
    for (uint8_t i = 0; i < 16; i++) printf(" %08lx", (unsigned long)r->a[i]);
    printf("\n");
    printf("crash backtrace %s", BACKTRACE_END_NAMES[r->end]);
    for (uint8_t i = 0; i < r->depth; i++) {
        printf(" %08lx:%08lx", (unsigned long)r->backtrace[i].pc, (unsigned long)r->backtrace[i].sp);
    }
    printf("\n");
    printf("crash end\n");
}
