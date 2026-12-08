#ifndef CART_WINDOWS_ESP32_H
#define CART_WINDOWS_ESP32_H
// The ESP32's cart windows (cart_windows.h).

// The firmware's vector page, mapped again here; carts reach every firmware function through its stubs.
// This is the top of IRAM0, the flash instruction window the app's own code runs from: esp_mm hands out
// addresses upward from the end of that code, so it would have to map megabytes before reaching these.
// IRAM1 and IROM0 look free, but enabling their cache buses hangs the chip (IDF's bootloader never does).
#define CART_VECTOR_VADDR 0x40380000
// Right behind the vector, so each call to a stub is a PC-relative call8 (+-512KB); IRAM0 ends at 0x40400000,
// CART_IMAGE_MAX behind it.
#define CART_TEXT_VADDR 0x40390000
// The instruction bus only allows 32-bit loads, so the same image pages are also mapped on the data bus for
// strings and other byte data. This sits at the top of DROM, far above the firmware's own rodata.
#define CART_RODATA_VADDR 0x3F780000
#define CART_RODATA_MAX 0x80000
// Each bus has its own MMU entries, so the loader maps the image's pages on both.
#define CART_RODATA_SHARES_TEXT_MAPPING 0

// .data and .bss; reserved from the heap for the firmware's lifetime.
#define CART_RAM_ADDR 0x3FFF4000

#endif
