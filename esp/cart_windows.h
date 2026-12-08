#ifndef CART_WINDOWS_H
#define CART_WINDOWS_H
// Where a cart's code, read-only data and RAM are while it runs, on the chip this firmware is for: each chip's
// buses map flash at their own addresses. Carts are linked for these, so a cart only runs on the chip it was built
// for, whose firmware's CART_ABI it carries (scripts/cart_vector.py). Shared by the loader and the cart linker
// script; scripts/cart_windows.py reads them for the scripts that place carts and name their addresses.
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32
#include "cart_windows_esp32.h"
#elif CONFIG_IDF_TARGET_ESP32S3
#include "cart_windows_esp32s3.h"
#else
#error "no cart windows for this chip"
#endif
#endif
