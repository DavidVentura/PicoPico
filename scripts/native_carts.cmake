# Every cart runs natively: its Lua is compiled to C by lua-but-worse, and its assets are embedded as C arrays.
# Generated files go to the build directory, since each build embeds carts differently (ELF images or static).
set(PICOPICO_DIR ${CMAKE_CURRENT_LIST_DIR}/..)
set(LUA_BUT_WORSE_RUNTIME
	${PICOPICO_DIR}/lua-but-worse/lua.c
	${PICOPICO_DIR}/lua-but-worse/fix32.c
	${PICOPICO_DIR}/lua-but-worse/lua_math.c
	${PICOPICO_DIR}/lua-but-worse/lua_table.c)
file(GLOB LUA_BUT_WORSE_COMPILER CONFIGURE_DEPENDS ${PICOPICO_DIR}/lua-but-worse/*.py ${PICOPICO_DIR}/lua-but-worse/grammar.lark)
set(LUA_BUT_WORSE_PYTHON ${PICOPICO_DIR}/lua-but-worse/.venv/bin/python CACHE FILEPATH "Python interpreter with lua-but-worse's dependencies (lark)")
set(GENERATED_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR}/generated ${GENERATED_DIR}/native)

function(native_cart_sources out_var cart)
	execute_process(COMMAND python3 -c "import sys; sys.path.insert(0, 'scripts'); from to_c import cart_identifier; from pathlib import Path; print(cart_identifier(Path('${cart}')), end='')"
		WORKING_DIRECTORY ${PICOPICO_DIR} OUTPUT_VARIABLE cart_id COMMAND_ERROR_IS_FATAL ANY)
	set(cart_c ${GENERATED_DIR}/native/${cart_id}.c)
	add_custom_command(
		OUTPUT ${cart_c}
		COMMAND ${LUA_BUT_WORSE_PYTHON} scripts/compile_native_carts.py --lua-but-worse lua-but-worse --out-dir ${GENERATED_DIR}/native ${cart}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${PICOPICO_DIR}/${cart} ${PICOPICO_DIR}/scripts/compile_native_carts.py ${PICOPICO_DIR}/scripts/to_c.py ${LUA_BUT_WORSE_COMPILER}
		)
	set(${out_var} ${cart_c} PARENT_SCOPE)
endfunction()

# link_mode is empty for ELF images embedded in the firmware, or --static-carts for carts linked into the executable
function(static_game_data out_var carts link_mode)
	list(TRANSFORM carts PREPEND ${PICOPICO_DIR}/ OUTPUT_VARIABLE cart_paths)
	set(header ${GENERATED_DIR}/generated/static_game_data.h)
	add_custom_command(
		OUTPUT ${header}
		COMMAND python3 scripts/to_c.py --emit-artifacts ${link_mode} ${carts} > ${header}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${cart_paths} ${PICOPICO_DIR}/scripts/to_c.py ${PICOPICO_DIR}/artifacts/font.lua ${PICOPICO_DIR}/artifacts/hud.p8
		)
	set(${out_var} ${header} PARENT_SCOPE)
endfunction()
