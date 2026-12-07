#include <assert.h>
#include <sys/mman.h>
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
