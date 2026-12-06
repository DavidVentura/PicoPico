# cmake -DPLAYER=play_<cart> -DOUT=DIR -P expect_launcher_returns.cmake: a game picked from the console's menu further
# down the list, once exited through the pause menu, leaves the menu as it was when the game was picked, the game
# highlighted and the rows scrolled as they were
file(MAKE_DIRECTORY ${OUT})
execute_process(COMMAND ${PLAYER} --launcher --frames 300 --scale 1
		--shot 1:${OUT}/top.png --press 3:d --press 5:d --press 7:d --shot 20:${OUT}/picked.png --press 22:o
		--press 150:p --press 160:u --press 170:o --shot 200:${OUT}/returned.png
	RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
	message(FATAL_ERROR "the player failed (${result}): ${output}${errors}")
endif()
file(SHA256 ${OUT}/top.png top)
file(SHA256 ${OUT}/picked.png picked)
file(SHA256 ${OUT}/returned.png returned)
if(top STREQUAL picked)
	message(FATAL_ERROR "moving down the list changed nothing on the screen, so the test shows nothing")
endif()
if(NOT picked STREQUAL returned)
	message(FATAL_ERROR "the menu after the game (${OUT}/returned.png) isn't as it was when the game was picked "
		"(${OUT}/picked.png)")
endif()
