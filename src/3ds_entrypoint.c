#include "main.c"

// The game runs on the main thread, whose stack libctru sizes by this. Compiled carts keep their locals in slot
// arrays on the stack and nest Lua calls on it, so a 3DS gives them the room a host's game thread has.
u32 __stacksize__ = 256 * 1024;

int main(int argc, char* argv[]) {
    int result = pico8_main();
    if (result != 0) stop_saying("the console couldn't start (%d)", result);
    threeds_shutdown();
    return 0;
}
