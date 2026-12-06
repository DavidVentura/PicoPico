pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- what pico-8 0.2.7 gives for less used parts of its api, each checked against the real one
-- serial(): the gpio pins and the delay take their length in 1/8ths, 0x808 queues whole bytes, the rest nothing
assert(serial(0xfe, 0x8000, 2.5) == 2.5, "gpio")
assert(serial(0x102, 0x8000, 4) == 0, "no such channel")
assert(serial() == 0, "no arguments")
assert(stat(108) == 0, "nothing queued")
assert(serial(0x808, 0x8000, 2.99) == 2.875, "pcm")
assert(stat(108) == 2, "whole bytes queued")
assert(stat(109) == 256, "pcm samples wanted")
-- cart data outside its 64 slots reads 0 and takes nothing
cartdata("picopico_api_probe")
dset(64, 5)
dset(-1, 3)
assert(dget(64) == 0 and dget(-1) == 0, "cart data out of range")
assert(holdframe() == nil, "holdframe")
-- stat() for what a console without a clipboard, a second display or the bbs has
assert(stat(4) == "" and stat(124) == "/", "clipboard and folder")
assert(stat(5) == 43 and stat(11) == 1, "version and displays")
assert(stat(100) == nil and stat(101) == nil and stat(64) == nil, "no breadcrumb, bbs id or menu item")
assert(stat(104) == false and stat(110) == false, "no frame-by-frame mode")
assert(stat(3) == 0 and stat(107) == 0 and stat(123) == 0, "zeros")
-- _set_fps paces flip(), and time() moves a 60th a frame at any rate but 30 (pico-8 rounds each to a little off)
_set_fps(60)
assert(stat(8) == 60, "target rate")
local t = time()
flip()
assert(abs(time() - t - 1 / 60) < 0.001, "a 60th")
_set_fps(20)
t = time()
flip()
assert(abs(time() - t - 1 / 60) < 0.001, "a 60th at 20fps too")
_set_fps(30)
t = time()
flip()
assert(abs(time() - t - 1 / 30) < 0.001, "a 30th at 30")
printh("api ok")
