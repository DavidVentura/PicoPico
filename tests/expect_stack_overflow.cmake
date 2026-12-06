# cmake -DPLAYER=play_stack_overflow -P expect_stack_overflow.cmake: the player of a cart that recurses without end
# stops with the game stack's error naming the cart, and fails
execute_process(COMMAND ${PLAYER} --frames 10 RESULT_VARIABLE result ERROR_VARIABLE errors OUTPUT_QUIET)
if(result EQUAL 0)
	message(FATAL_ERROR "the player passed: ${errors}")
endif()
if(NOT errors MATCHES "stack overflow: stack_overflow ran out of the game's [0-9]+-byte stack")
	message(FATAL_ERROR "the player failed (${result}) without the stack overflow error: ${errors}")
endif()
