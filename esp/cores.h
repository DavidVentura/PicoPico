#ifndef CORES_H
#define CORES_H
// The game's task has core 1 to itself: its frame is the hot path, and sharing a core made it and the display
// take turns at the scheduler's tick. The display, sound, the debug console and its profiler, and ESP-IDF's own
// tasks (Wi-Fi among them) share core 0.
#define GAME_CORE 1
#define SYSTEM_CORE 0
#endif
