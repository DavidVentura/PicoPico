// a partition over memory, which the test defines (tests/test_esp_cart_store.c)
#pragma once
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERROR_CHECK(x)          \
    do {                            \
        esp_err_t checked = (x);    \
        assert(checked == ESP_OK);  \
        (void)checked;              \
    } while (0)
typedef struct {
    uint32_t address;
    uint32_t size;
} esp_partition_t;
typedef enum { ESP_PARTITION_TYPE_DATA = 1 } esp_partition_type_t;
#define ESP_PARTITION_SUBTYPE_ANY 0xff
const esp_partition_t* esp_partition_find_first(esp_partition_type_t type, int subtype, const char* label);
esp_err_t esp_partition_read(const esp_partition_t* partition, size_t offset, void* dst, size_t size);
esp_err_t esp_partition_write(const esp_partition_t* partition, size_t offset, const void* src, size_t size);
esp_err_t esp_partition_erase_range(const esp_partition_t* partition, size_t offset, size_t size);
