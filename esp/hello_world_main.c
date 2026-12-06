#include "cores.h"
#include <inttypes.h>
#include <stdio.h>

#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#define SCREEN_HEIGHT CONFIG_HEIGHT
#define SCREEN_WIDTH CONFIG_WIDTH
#define HUD_HEIGHT 8
#include <driver/gpio.h>
#include <driver/spi_master.h>

#include "ili9340.h"

TFT_t dev;
#include "backend.c"
#include "main.c"

void _main(void *pvParameters) {
    int result = pico8_main();
    // a FreeRTOS task function must never return; the console has nothing to fall back to
    printf("pico8_main exited with %d\n", result);
    abort();
}

void app_main(void)
{
    crash_record_boot();
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);
    uint32_t flash_size;
    ESP_ERROR_CHECK(esp_flash_get_size(NULL, &flash_size));
    printf("%s with %d CPU core(s), silicon revision %d, %" PRIu32 "MB flash\n",
            CONFIG_IDF_TARGET, chip_info.cores, chip_info.revision, flash_size / (1024 * 1024));
    printf("Minimum free heap size: %" PRIu32 " bytes\n", esp_get_minimum_free_heap_size());

    for (uint8_t i = 0; i < 2; i++) {
        strips[i] = (uint8_t*)heap_caps_malloc(STRIP_BYTES, MALLOC_CAP_DMA);
        assert(strips[i]);
    }
    snapshot_free = xSemaphoreCreateBinary();
    snapshot_ready = xSemaphoreCreateBinary();
    xSemaphoreGive(snapshot_free);
    display_lock = xSemaphoreCreateMutex();
    debug_console_start();
    // compiled carts keep their locals in on-stack slot arrays, and nested Lua calls stack them up
    xTaskCreatePinnedToCore(_main, "main", 1024*16, NULL, 2, NULL, GAME_CORE);
    xTaskCreatePinnedToCore(put_buffer, "put_buffer", 1024*6, NULL, 2, NULL, SYSTEM_CORE);
}
