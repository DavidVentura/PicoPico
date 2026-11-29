# Every cart runs natively: its Lua is compiled to C by lbw (lua-but-worse), and its assets are embedded as C
# arrays. Generated files go to the build directory, since each build embeds carts differently.
set(PICOPICO_DIR ${CMAKE_CURRENT_LIST_DIR}/..)
set(LBW_RUNTIME
	${PICOPICO_DIR}/lua-but-worse/rt/rt.c
	${PICOPICO_DIR}/lua-but-worse/rt/builtins.c
	${PICOPICO_DIR}/lua-but-worse/fix32.c)
set(LBW_INCLUDE_DIRS ${PICOPICO_DIR}/lua-but-worse/rt ${PICOPICO_DIR}/lua-but-worse ${PICOPICO_DIR}/src)
set(LBW_COMPILER_DEPS
	${PICOPICO_DIR}/lua-but-worse/lbw/lexer.py ${PICOPICO_DIR}/lua-but-worse/lbw/parser.py
	${PICOPICO_DIR}/lua-but-worse/lbw/resolve.py ${PICOPICO_DIR}/lua-but-worse/lbw/codegen.py
	${PICOPICO_DIR}/lua-but-worse/lbw/compile.py ${PICOPICO_DIR}/lua-but-worse/lbw/fix32.py
	${PICOPICO_DIR}/lua-but-worse/lbw/ast.py ${PICOPICO_DIR}/lua-but-worse/rt/builtins.h
	${PICOPICO_DIR}/src/console_api.h)
set(GENERATED_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR}/generated ${GENERATED_DIR}/native)
find_program(PYTHON3 python3 REQUIRED)

function(native_cart_sources out_var cart)
	execute_process(COMMAND ${PYTHON3} -c "import sys; sys.path.insert(0, 'scripts'); from to_c import cart_identifier; from pathlib import Path; print(cart_identifier(Path('${cart}')), end='')"
		WORKING_DIRECTORY ${PICOPICO_DIR} OUTPUT_VARIABLE cart_id COMMAND_ERROR_IS_FATAL ANY)
	set(cart_c ${GENERATED_DIR}/native/${cart_id}.c)
	add_custom_command(
		OUTPUT ${cart_c}
		COMMAND ${PYTHON3} scripts/compile_native_carts.py --out-dir ${GENERATED_DIR}/native ${cart}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${PICOPICO_DIR}/${cart} ${PICOPICO_DIR}/scripts/compile_native_carts.py ${PICOPICO_DIR}/scripts/to_c.py ${LBW_COMPILER_DEPS}
		)
	set(${out_var} ${cart_c} PARENT_SCOPE)
endfunction()

# link_mode is empty for ELF images embedded in the firmware, or --static-carts for carts linked into the executable
function(static_game_data out_var carts link_mode)
	list(TRANSFORM carts PREPEND ${PICOPICO_DIR}/ OUTPUT_VARIABLE cart_paths)
	set(header ${GENERATED_DIR}/generated/static_game_data.h)
	add_custom_command(
		OUTPUT ${header}
		COMMAND ${PYTHON3} scripts/to_c.py --emit-artifacts ${link_mode} ${carts} > ${header}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${cart_paths} ${PICOPICO_DIR}/scripts/to_c.py ${PICOPICO_DIR}/artifacts/font.lua ${PICOPICO_DIR}/artifacts/hud.p8
		)
	set(${out_var} ${header} PARENT_SCOPE)
endfunction()
