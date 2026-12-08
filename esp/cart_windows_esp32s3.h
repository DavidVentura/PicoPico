#ifndef CART_WINDOWS_ESP32S3_H
#define CART_WINDOWS_ESP32S3_H
// The ESP32-S3's cart windows (cart_windows.h).

// The firmware's vector page, mapped again here; carts reach every firmware function through its stubs. The
// instruction and data buses see flash and PSRAM through one 32MB space of MMU pages, which esp_mm hands out
// upward from the end of the app's own code and data, PSRAM's 8MB among them; these are its top 512KB.
#define CART_VECTOR_VADDR 0x43F80000
// Right behind the vector, so each call to a stub is a PC-relative call8 (+-512KB); the bus ends CART_IMAGE_MAX
// behind it, at 0x44000000.
#define CART_TEXT_VADDR 0x43F90000
// The instruction bus only allows 32-bit loads, so strings and other byte data are read through the data bus,
// where the same MMU page shows the same image byte at the same offset into the 32MB space.
#define CART_RODATA_VADDR 0x3DF90000
#define CART_RODATA_MAX 0x70000
// The text window's MMU pages are the rodata window's too, so the loader maps the image once.
#define CART_RODATA_SHARES_TEXT_MAPPING 1

// .data and .bss; reserved from the heap for the firmware's lifetime, at the top of the main internal RAM below
// what the ROM's startup stack keeps until app_main.
#define CART_RAM_ADDR 0x3FCE0000

#endif
