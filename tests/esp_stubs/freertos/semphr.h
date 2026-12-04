// one task in a test: a lock that is always free
#pragma once
#include "FreeRTOS.h"
typedef void* SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) {
    static int lock;
    return &lock;
}
#define xSemaphoreTake(lock, ticks) ((void)(lock), (void)(ticks), 1)
#define xSemaphoreGive(lock) ((void)(lock), 1)
