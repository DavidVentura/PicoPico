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

# cart paths are relative to the repository, or absolute for carts kept elsewhere
function(native_cart_sources out_var cart)
	get_filename_component(cart_path ${cart} ABSOLUTE BASE_DIR ${PICOPICO_DIR})
	execute_process(COMMAND ${PYTHON3} -c "import sys; sys.path.insert(0, 'scripts'); from to_c import cart_identifier; from pathlib import Path; print(cart_identifier(Path('${cart}')), end='')"
		WORKING_DIRECTORY ${PICOPICO_DIR} OUTPUT_VARIABLE cart_id COMMAND_ERROR_IS_FATAL ANY)
	set(cart_c ${GENERATED_DIR}/native/${cart_id}.c)
	add_custom_command(
		OUTPUT ${cart_c}
		COMMAND ${PYTHON3} scripts/compile_native_carts.py --out-dir ${GENERATED_DIR}/native ${cart}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${cart_path} ${PICOPICO_DIR}/scripts/compile_native_carts.py ${PICOPICO_DIR}/scripts/to_c.py ${LBW_COMPILER_DEPS}
		)
	set(${out_var} ${cart_c} PARENT_SCOPE)
endfunction()

function(static_game_data out_var carts)
	set(cart_paths)
	foreach(cart ${carts})
		get_filename_component(cart_path ${cart} ABSOLUTE BASE_DIR ${PICOPICO_DIR})
		list(APPEND cart_paths ${cart_path})
	endforeach()
	set(header ${GENERATED_DIR}/generated/static_game_data.h)
	add_custom_command(
		OUTPUT ${header}
		COMMAND ${PYTHON3} scripts/to_c.py --emit-artifacts ${carts} > ${header}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${cart_paths} ${PICOPICO_DIR}/scripts/to_c.py ${PICOPICO_DIR}/artifacts/font.lua ${PICOPICO_DIR}/artifacts/hud.p8
		)
	# executables that include the header depend on this target instead of listing the header: every target
	# listing it would get its own copy of the command, and parallel builds would regenerate it under each other
	add_custom_target(static_game_data DEPENDS ${header})
	set(${out_var} ${header} PARENT_SCOPE)
endfunction()

# Links carts' compiled C into a host executable. Each cart's entry point is renamed after its id and its
# other symbols are localized, so carts can share an executable and can't clash with libc; a generated table
# lets native_cart_static.c find them by id. Executables built with the same `variant` share cart objects,
# compiled with the options that follow.
function(link_static_carts target variant carts)
	set(decls "")
	set(entries "")
	foreach(cart ${carts})
		native_cart_sources(cart_c ${cart})
		get_filename_component(id ${cart_c} NAME_WE)
		set(lib ${variant}_cart_${id})
		set(obj ${CMAKE_CURRENT_BINARY_DIR}/${lib}.o)
		if(NOT TARGET ${lib})
			add_library(${lib} OBJECT ${cart_c})
			target_compile_options(${lib} PRIVATE ${ARGN})
			target_include_directories(${lib} PRIVATE ${LBW_INCLUDE_DIRS})
			add_custom_command(
				OUTPUT ${obj}
				COMMAND ${CMAKE_OBJCOPY} --redefine-sym cart_exports=cart_exports_${id} --keep-global-symbol=cart_exports_${id} $<TARGET_OBJECTS:${lib}> ${obj}
				DEPENDS ${lib} $<TARGET_OBJECTS:${lib}>
				COMMAND_EXPAND_LISTS
				)
			# one target owns the command; executables depending on the output directly could run it concurrently
			add_custom_target(${lib}_localized DEPENDS ${obj})
		endif()
		add_dependencies(${target} ${lib}_localized)
		target_link_libraries(${target} PRIVATE ${obj})
		string(APPEND decls "const rt_cart* cart_exports_${id}(void);\n")
		string(APPEND entries "    {\"${id}\", cart_exports_${id}},\n")
	endforeach()
	list(LENGTH carts count)
	set(table ${CMAKE_CURRENT_BINARY_DIR}/${target}_carts.c)
	file(CONFIGURE OUTPUT ${table} CONTENT "#include \"native_cart_static.h\"\n${decls}const StaticCart static_carts[] = {\n${entries}};\nconst size_t static_cart_count = ${count};\n" @ONLY)
	target_sources(${target} PRIVATE ${table})
endfunction()
