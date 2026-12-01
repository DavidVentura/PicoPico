#ifndef CONSOLE_API_H
#define CONSOLE_API_H
#include "rt.h"

// The pico-8 console functions the engine provides to carts, each implemented as p8_<name> with the lbw
// builtin calling convention. The compiler reads this list to resolve calls, and the firmware exports
// every entry to the ELF loader, so it is the one place that defines the console API.
#define CONSOLE_API(X) \
    X(btn) X(btnp) X(camera) X(cartdata) X(circ) X(circfill) X(clip) X(cls) X(color) X(cstore) X(cursor) \
    X(dget) X(dset) X(extcmd) X(fget) X(fillp) X(flip) X(fset) X(line) X(load) X(ls) X(map) X(memcpy) X(memset) \
    X(menuitem) X(mget) X(mset) X(music) X(oval) X(ovalfill) X(pal) X(palt) X(peek) X(peek2) X(peek4) \
    X(pget) X(poke) X(poke2) X(poke4) X(print) X(pset) X(rect) X(rectfill) X(reload) X(reset) X(rrect) X(rrectfill) X(run) X(sfx) X(sget) \
    X(spr) X(sset) X(sspr) X(stat) X(tline) X(t) X(time)

// Entries the compiler calls instead of the generic one when it can tell which fits a call, taking the first
// that does: X(name, function, result, fewest, most, parameters...). A call fits when it passes between fewest
// and most arguments (MANY: no limit) and gives a number to every NUM parameter it passes; a call whose
// argument count is unknown only fits an entry for any count without NUM parameters. Results are NONE, NUMBER
// (fix32 bits), BOOLEAN or SCALAR (an rt_value holding no reference). Parameters are NUM(default), fix32 bits
// in an int32_t with the default for a missing argument, VALUE, an rt_value that is nil when missing, or ARGS,
// the argument array as the call gives it. The firmware exports every function named here.
#define CONSOLE_DIRECT_API(X) \
    X(time, p8_time_value, NUMBER, 0, MANY) \
    X(t, p8_time_value, NUMBER, 0, MANY) \
    X(print, p8_print_cursor, NONE, 0, 2, ARGS) \
    X(print, p8_print_at, NUMBER, 3, MANY, ARGS) \
    X(sfx, p8_sfx_raw, NONE, 0, MANY, NUM(0), NUM(-1), NUM(0), NUM(0)) \
    X(sfx, p8_sfx_args, NONE, 0, MANY, ARGS) \
    X(spr, p8_spr_raw, NONE, 0, 5, NUM(0), NUM(0), NUM(0), NUM(1), NUM(1)) \
    X(spr, p8_spr_args, NONE, 0, MANY, ARGS) \
    X(pal, p8_pal_reset, NONE, 0, 0) \
    X(pal, p8_pal_raw, NONE, 1, MANY, NUM(0), NUM(0), NUM(0)) \
    X(pal, p8_pal_args, NONE, 0, MANY, ARGS) \
    X(btn, p8_btn_mask, NUMBER, 0, 0) \
    X(btn, p8_btn_raw, BOOLEAN, 1, MANY, NUM(0), NUM(0)) \
    X(btn, p8_btn_value, BOOLEAN, 1, MANY, VALUE, VALUE) \
    X(btn, p8_btn_args, SCALAR, 0, MANY, ARGS) \
    X(btnp, p8_btnp_mask, NUMBER, 0, 0) \
    X(btnp, p8_btnp_raw, BOOLEAN, 1, MANY, NUM(0), NUM(0)) \
    X(btnp, p8_btnp_value, BOOLEAN, 1, MANY, VALUE, VALUE) \
    X(btnp, p8_btnp_args, SCALAR, 0, MANY, ARGS)

int32_t p8_time_value(void);
int32_t p8_print_at(const rt_value* args, uint16_t nargs);
void p8_print_cursor(const rt_value* args, uint16_t nargs);

void p8_sfx_raw(int32_t n, int32_t channel, int32_t offset, int32_t length);
void p8_sfx_args(const rt_value* args, uint16_t nargs);
void p8_spr_raw(int32_t n, int32_t x, int32_t y, int32_t w, int32_t h);
void p8_spr_args(const rt_value* args, uint16_t nargs);
void p8_pal_reset(void);
void p8_pal_raw(int32_t color, int32_t to, int32_t mode);
void p8_pal_args(const rt_value* args, uint16_t nargs);
int32_t p8_btn_mask(void);
int32_t p8_btnp_mask(void);
bool p8_btn_raw(int32_t idx, int32_t player);
bool p8_btnp_raw(int32_t idx, int32_t player);
bool p8_btn_value(rt_value idx, rt_value player);
bool p8_btnp_value(rt_value idx, rt_value player);
rt_value p8_btn_args(const rt_value* args, uint16_t nargs);
rt_value p8_btnp_args(const rt_value* args, uint16_t nargs);

#define CONSOLE_DECLARE(name) void p8_##name(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs);
CONSOLE_API(CONSOLE_DECLARE)
#undef CONSOLE_DECLARE

#endif
