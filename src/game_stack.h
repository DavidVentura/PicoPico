#ifndef GAME_STACK_H
#define GAME_STACK_H
// The game's thread has the ESP's stack scaled to the host's frames (game_stack.c), which models the cart's and the
// runtime's frames only. A host library's work has nothing like it on the board and can go far deeper (SDL presenting
// through a GL driver that compiles shaders), so the game asks the thread that started it, which has an ordinary stack,
// to do that work, and waits for it. SDL also wants its window drawn on from the thread that made it.
typedef void (*HostWork)(void* state);
// work(state) on the host thread, returning when it's done
void host_call(HostWork work, void* state);
#endif
