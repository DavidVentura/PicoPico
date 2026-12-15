# cmake -DPLAYER=play_main_loop -P expect_main_loop.cmake: the player of tests/carts/main_loop.p8 prints what pico-8
# 0.2.7 prints for it, as the main loop finds the callbacks the cart defines as it runs
execute_process(COMMAND ${PLAYER} --frames 10 RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
	message(FATAL_ERROR "the player failed (${result}): ${errors}")
endif()
set(expected "update 1 0.0667
draw 1
update 2 0.1
draw 2
update 3 0.1333
draw 3
update60 4 0.15
update60 5 0.1667
draw 5
update60 6 0.1833
update60 7 0.2
draw 7
update60 8 0.2167
update60 9 0.2333
draw 9
update 10 0.2667
draw 10
")
string(FIND "${output}" "${expected}" at)
if(at EQUAL -1)
	message(FATAL_ERROR "the cart's output isn't pico-8's:\n${expected}\nbut:\n${output}")
endif()
