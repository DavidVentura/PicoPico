pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- recurses without end, as a cart's bug can; on the console that runs out of the game's stack, and the host
-- harness must stop it there too, naming the cart (tests/expect_stack_overflow.cmake)
function deeper(n)
 return deeper(n+1)+1
end
function _update()
 deeper(0)
end
