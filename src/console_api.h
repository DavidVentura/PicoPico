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
    X(pget) X(poke) X(poke2) X(poke4) X(print) X(pset) X(rect) X(rectfill) X(reload) X(rrect) X(rrectfill) X(run) X(sfx) X(sget) \
    X(spr) X(sset) X(sspr) X(stat) X(tline) X(t) X(time)

#define CONSOLE_DECLARE(name) void p8_##name(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs);
CONSOLE_API(CONSOLE_DECLARE)
#undef CONSOLE_DECLARE

#endif
