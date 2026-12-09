#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "game_stack.h"

// The ESP runs the game in a task with a small stack of its own (esp/hello_world_main.c), which a cart that nests
// calls too deep runs out of. The host's main thread has megabytes, where such a cart recurses on for ages, and one
// that only just fits on the board passes with room to spare. So the host runs the game in a thread whose stack is
// the ESP's scaled to the host's frames, and an unmapped area below it ends the run naming the cart.
#ifndef GAME_STACK_BYTES
#error "GAME_STACK_BYTES, the game thread's stack, comes from the build (CMakeLists.txt)"
#endif

#define GAME_STACK_TEXT_(n) #n
#define GAME_STACK_TEXT(n) GAME_STACK_TEXT_(n)

// the exit status of a run whose game ran out of stack
#define GAME_STACK_OVERFLOW_EXIT 3
// What lies below the stack, unmapped: a frame bigger than a page still lands in it, as the host compiler probes
// each page of a large frame (-fstack-clash-protection).
#define GAME_STACK_GUARD_BYTES (64 * 1024)
// Above the game's frames: the C library's thread block and thread-local storage, at the top of the stack it's
// given, and the thread's first frames.
#define GAME_STACK_TOP_BYTES (64 * 1024)
// the handler's own stack, as the faulting thread's has no room left
#define GAME_STACK_SIGNAL_BYTES (64 * 1024)

typedef int (*GameMain)(void);

typedef enum { GAME_RUNNING, GAME_ENDED } GameRun;

typedef struct {
    uint8_t* base;
    size_t size;
    // the unmapped bottom of the region, [base, guard_end)
    uintptr_t guard_end;
    GameMain game;
    int result;
    // the thread that started the game, which does the host calls it asks for while it waits
    pthread_t host;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    GameRun run;
    // the call asked of the host thread, NULL when none is waiting
    HostWork work;
    void* work_state;
} GameStack;

static GameStack game_stack = {.lock = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};
static struct sigaction game_stack_previous;

static void game_stack_say(const char* text) {
    size_t left = strlen(text);
    while (left > 0) {
        ssize_t written = write(STDERR_FILENO, text, left);
        if (written <= 0) return;
        text += written;
        left -= written;
    }
}

static void game_stack_fault(int signal, siginfo_t* info, void* context) {
    uintptr_t at = (uintptr_t)info->si_addr;
    if (at < (uintptr_t)game_stack.base || at >= game_stack.guard_end) {
        // not the game's stack running out: the fault comes again on return, for whoever handled it before
        sigaction(SIGSEGV, &game_stack_previous, NULL);
        return;
    }
    // the cart starting is the one handoff names, from its top-level code on
    const char* cart = handoff.cart != NULL ? handoff.cart->id : "the console's menu";
    game_stack_say("stack overflow: ");
    game_stack_say(cart);
    game_stack_say(" ran out of the game's " GAME_STACK_TEXT(GAME_STACK_BYTES) "-byte stack\n");
    _exit(GAME_STACK_OVERFLOW_EXIT);
}

static void game_stack_catch_overflow(void) {
    // per thread, so it's the game's own; mapped, as AddressSanitizer unmaps a thread's when the thread ends
    void* signal_memory = mmap(NULL, GAME_STACK_SIGNAL_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (signal_memory == MAP_FAILED) {
        perror("game stack: mmap of the signal stack");
        abort();
    }
    stack_t signal_stack = {.ss_sp = signal_memory, .ss_size = GAME_STACK_SIGNAL_BYTES};
    if (sigaltstack(&signal_stack, NULL) != 0) {
        perror("game stack: sigaltstack");
        abort();
    }
    struct sigaction action = {.sa_sigaction = game_stack_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGSEGV, &action, &game_stack_previous) != 0) {
        perror("game stack: sigaction");
        abort();
    }
}

static void* game_stack_thread(void* unused) {
    game_stack_catch_overflow();
    const uintptr_t page = sysconf(_SC_PAGESIZE);
    // the game gets GAME_STACK_BYTES below this frame: the unmapped area starts at the page boundary under that,
    // and the frames between, less than a page, are skipped
    const uintptr_t lowest = (uintptr_t)__builtin_frame_address(0) - GAME_STACK_BYTES;
    game_stack.guard_end = lowest & ~(page - 1);
    if (game_stack.guard_end < (uintptr_t)game_stack.base + GAME_STACK_GUARD_BYTES) {
        fprintf(stderr, "game stack: the thread started too low in its stack for the guard\n");
        abort();
    }
    if (mprotect(game_stack.base, game_stack.guard_end - (uintptr_t)game_stack.base, PROT_NONE) != 0) {
        perror("game stack: mprotect");
        abort();
    }
    void* skipped = __builtin_alloca(lowest - game_stack.guard_end);
    // an allocation nothing reads would be dropped
    __asm__ volatile("" : : "r"(skipped) : "memory");
    game_stack.result = game_stack.game();
    pthread_mutex_lock(&game_stack.lock);
    game_stack.run = GAME_ENDED;
    pthread_cond_broadcast(&game_stack.changed);
    pthread_mutex_unlock(&game_stack.lock);
    return NULL;
}

void host_call(HostWork work, void* state) {
    if (pthread_equal(pthread_self(), game_stack.host)) {
        fprintf(stderr, "game stack: the host thread asked itself for a host call\n");
        abort();
    }
    pthread_mutex_lock(&game_stack.lock);
    game_stack.work = work;
    game_stack.work_state = state;
    pthread_cond_broadcast(&game_stack.changed);
    while (game_stack.work != NULL) pthread_cond_wait(&game_stack.changed, &game_stack.lock);
    pthread_mutex_unlock(&game_stack.lock);
}

// the host calls the game asks for, one at a time, until it ends
static void game_stack_serve(void) {
    pthread_mutex_lock(&game_stack.lock);
    while (true) {
        while (game_stack.work == NULL && game_stack.run == GAME_RUNNING) {
            pthread_cond_wait(&game_stack.changed, &game_stack.lock);
        }
        if (game_stack.work == NULL) break;
        HostWork work = game_stack.work;
        void* state = game_stack.work_state;
        pthread_mutex_unlock(&game_stack.lock);
        work(state);
        pthread_mutex_lock(&game_stack.lock);
        game_stack.work = NULL;
        pthread_cond_broadcast(&game_stack.changed);
    }
    pthread_mutex_unlock(&game_stack.lock);
}

// game's result, from a thread with the game's stack
static int game_stack_run(GameMain game) {
    const size_t page = sysconf(_SC_PAGESIZE);
    // in whole pages, which Android's C library insists a thread's stack is
    game_stack.size = (GAME_STACK_GUARD_BYTES + page + GAME_STACK_BYTES + GAME_STACK_TOP_BYTES + page - 1) & ~(page - 1);
    game_stack.base = mmap(NULL, game_stack.size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (game_stack.base == MAP_FAILED) {
        perror("game stack: mmap");
        abort();
    }
    game_stack.game = game;
    game_stack.host = pthread_self();
    game_stack.run = GAME_RUNNING;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (pthread_attr_setstack(&attr, game_stack.base, game_stack.size) != 0) {
        fprintf(stderr, "game stack: pthread_attr_setstack refused the stack\n");
        abort();
    }
    pthread_t thread;
    int failed = pthread_create(&thread, &attr, game_stack_thread, NULL);
    if (failed != 0) {
        fprintf(stderr, "game stack: can't start the game's thread: %s\n", strerror(failed));
        abort();
    }
    game_stack_serve();
    pthread_join(thread, NULL);
    pthread_attr_destroy(&attr);
    return game_stack.result;
}
