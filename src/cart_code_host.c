#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#include "cart_loaded.h"

// A host maps a cart's memory of its own, anonymous, so it starts zeroed, and runnable from the start.

uint8_t* cart_code_alloc(size_t size) {
    void* memory = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return memory == MAP_FAILED ? NULL : memory;
}

void cart_code_ready(uint8_t* memory, size_t size) {
    // a machine whose instruction cache doesn't follow writes, such as AArch64's, has to be told
    __builtin___clear_cache((char*)memory, (char*)memory + size);
}

void cart_code_free(uint8_t* memory, size_t size) {
    int unmapped = munmap(memory, size);
    assert(unmapped == 0);
}

// perf names what runs in anonymous memory from this file of its own convention, which it reads when reporting; a
// cart loaded later where an earlier one ran adds names over the same addresses, which perf can't tell apart
void cart_code_named(const uint8_t* memory, const CartSymbol* symbols, uint32_t count) {
    char path[64];
    snprintf(path, sizeof(path), "/tmp/perf-%ld.map", (long)getpid());
    FILE* map = fopen(path, "a");
    // the names only help a profiler, so a host that can't keep them still runs the cart
    if (map == NULL) {
        perror(path);
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        fprintf(map, "%" PRIxPTR " %" PRIx32 " %s\n", (uintptr_t)(memory + symbols[i].offset), symbols[i].size,
                symbols[i].name);
    }
    int closed = fclose(map);
    assert(closed == 0);
}
