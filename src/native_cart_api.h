#ifndef NATIVE_CART_API_H
#define NATIVE_CART_API_H
// Shared between the firmware and natively compiled carts (which get it via -include).
// The firmware implements each console function as cart_api_<name> and exports it under that name;
// carts keep calling the pico-8 name, mapped below, so names like srand don't collide with libc's.
#include "lua.h"
#include "lua_math.h"
#include "lua_table.h"

#define NATIVE_CART_API(X) \
    X(btn) X(btnp) X(camera) X(cartdata) X(circ) X(circfill) X(clip) X(cls) X(color) X(cursor) \
    X(dget) X(dset) X(fget) X(fillp) X(flip) X(line) X(map) X(menuitem) X(mget) X(mset) X(music) \
    X(oval) X(ovalfill) X(pal) X(palt) X(pget) X(poke) X(print) X(pset) X(rect) X(rectfill) \
    X(sfx) X(sget) X(spr) X(srand) X(sset) X(sspr) X(stat)

#define DECLARE_CART_API(name) TValue_t cart_api_##name(TVSlice_t args);
NATIVE_CART_API(DECLARE_CART_API)
#undef DECLARE_CART_API
TValue_t cart_api_time(void);

typedef struct {
    Func_t lua_main;
    Func_t init;
    Func_t update;
    Func_t update60;
    Func_t draw;
} CartExports;

// the cart's entry point; on the device the ELF loader calls it, host builds link it directly
const CartExports* cart_exports(void);

#ifdef NATIVE_CART
// must list exactly the names in NATIVE_CART_API
#define btn       cart_api_btn
#define btnp      cart_api_btnp
#define camera    cart_api_camera
#define cartdata  cart_api_cartdata
#define circ      cart_api_circ
#define circfill  cart_api_circfill
#define clip      cart_api_clip
#define cls       cart_api_cls
#define color     cart_api_color
#define cursor    cart_api_cursor
#define dget      cart_api_dget
#define dset      cart_api_dset
#define fget      cart_api_fget
#define fillp     cart_api_fillp
#define flip      cart_api_flip
#define line      cart_api_line
#define map       cart_api_map
#define menuitem  cart_api_menuitem
#define mget      cart_api_mget
#define mset      cart_api_mset
#define music     cart_api_music
#define oval      cart_api_oval
#define ovalfill  cart_api_ovalfill
#define pal       cart_api_pal
#define palt      cart_api_palt
#define pget      cart_api_pget
#define poke      cart_api_poke
#define print     cart_api_print
#define pset      cart_api_pset
#define rect      cart_api_rect
#define rectfill  cart_api_rectfill
#define sfx       cart_api_sfx
#define sget      cart_api_sget
#define spr       cart_api_spr
#define srand     cart_api_srand
#define sset      cart_api_sset
#define sspr      cart_api_sspr
#define stat      cart_api_stat
// the compiler lowers time() to a direct call to _time() with no arguments
#define _time     cart_api_time
#endif

#endif
