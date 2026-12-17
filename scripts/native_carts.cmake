# Every cart runs natively: its Lua is compiled to C by lbw (lua-but-worse), and its assets are embedded as C
# arrays. Generated files go to the build directory, since each build embeds carts differently.
set(PICOPICO_DIR ${CMAKE_CURRENT_LIST_DIR}/..)
set(LBW_RUNTIME
	${PICOPICO_DIR}/lua-but-worse/rt/rt.c
	${PICOPICO_DIR}/lua-but-worse/rt/builtins.c
	${PICOPICO_DIR}/lua-but-worse/fix32.c)
set(LBW_INCLUDE_DIRS ${PICOPICO_DIR}/lua-but-worse/rt ${PICOPICO_DIR}/lua-but-worse ${PICOPICO_DIR}/src)
# every compiler module: a hand-kept list misses new ones, and carts built from a stale compiler go unnoticed
file(GLOB LBW_COMPILER_MODULES CONFIGURE_DEPENDS ${PICOPICO_DIR}/lua-but-worse/lbw/*.py
	${PICOPICO_DIR}/lua-but-worse/lbw/valueflow/*.py)
# the compiler runs the runtime's builtins on constants, so what the runtime computes is in the carts' C too; every
# header, as rt.h includes others (slot_kinds.h) that a list of the ones the compiler reads itself would miss
file(GLOB LBW_RUNTIME_HEADERS CONFIGURE_DEPENDS ${PICOPICO_DIR}/lua-but-worse/rt/*.h)
set(LBW_COMPILER_DEPS ${LBW_COMPILER_MODULES} ${LBW_RUNTIME} ${PICOPICO_DIR}/lua-but-worse/lbw/evaluate.c
	${LBW_RUNTIME_HEADERS} ${PICOPICO_DIR}/lua-but-worse/fix32.h ${PICOPICO_DIR}/src/console_api.h)
set(GENERATED_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR}/generated ${GENERATED_DIR}/native)
find_program(PYTHON3 python3 REQUIRED)
# tests build their carts with every kind the compiler proves checked at runtime, so an unsound proof fails there
if(BACKEND STREQUAL "TEST")
	set(checked_kinds_default ON)
else()
	set(checked_kinds_default OFF)
endif()
option(PICOPICO_CHECKED_KINDS "Check at runtime every kind lbw relies on" ${checked_kinds_default})
set(CHECKED_KINDS_FLAG $<$<BOOL:${PICOPICO_CHECKED_KINDS}>:--checked-kinds>)

# cart paths are relative to the repository, or absolute for carts kept elsewhere
function(native_cart_sources out_var cart)
	get_filename_component(cart_path ${cart} ABSOLUTE BASE_DIR ${PICOPICO_DIR})
	execute_process(COMMAND ${PYTHON3} -c "import sys; sys.path.insert(0, 'scripts'); from to_c import cart_identifier; from pathlib import Path; print(cart_identifier(Path('${cart}')), end='')"
		WORKING_DIRECTORY ${PICOPICO_DIR} OUTPUT_VARIABLE cart_id COMMAND_ERROR_IS_FATAL ANY)
	set(cart_c ${GENERATED_DIR}/native/${cart_id}.c)
	# the carts its load() and reload() can name, which games_manifest makes its game of
	set(cart_loads ${GENERATED_DIR}/native/${cart_id}.loads)
	# what the BBS lists it by, which names it when it was fetched (scripts/bbs_listing.py); one fetched later
	# changes the cart's directory, which cart_games watches, so it's found then
	string(REGEX REPLACE "\\.p8$" ".bbs.json" cart_listing ${cart_path})
	set(listing_deps)
	if(EXISTS ${cart_listing})
		set(listing_deps ${cart_listing})
	endif()
	add_custom_command(
		OUTPUT ${cart_c} ${cart_loads}
		COMMAND ${PYTHON3} scripts/compile_native_carts.py --out-dir ${GENERATED_DIR}/native --cache ${CMAKE_BINARY_DIR}/lbw ${CHECKED_KINDS_FLAG} ${cart}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${cart_path} ${listing_deps} ${PICOPICO_DIR}/scripts/compile_native_carts.py ${PICOPICO_DIR}/scripts/to_c.py
			${PICOPICO_DIR}/scripts/bbs_listing.py ${PICOPICO_DIR}/scripts/games.py ${LBW_COMPILER_DEPS}
		)
	set(${out_var} ${cart_c} PARENT_SCOPE)
endfunction()

function(static_game_data out_var)
	set(header ${GENERATED_DIR}/generated/static_game_data.h)
	add_custom_command(
		OUTPUT ${header}
		COMMAND ${PYTHON3} scripts/to_c.py > ${header}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${PICOPICO_DIR}/scripts/to_c.py ${PICOPICO_DIR}/artifacts/font.lua ${PICOPICO_DIR}/artifacts/hud.p8
		)
	# executables that include the header depend on this target instead of listing the header: every target
	# listing it would get its own copy of the command, and parallel builds would regenerate it under each other
	add_custom_target(static_game_data DEPENDS ${header})
	set(${out_var} ${header} PARENT_SCOPE)
endfunction()

# Builds carts as cart files for a console on this machine that loads them into RAM (scripts/cart_file.py
# --loaded), and the table of console functions their imports index. Position-independent, so a cart runs
# wherever it's loaded; hidden symbols keep its own calls direct, which leaves only its pointers and its calls
# into the console to relocate.
# Two settings of the build's apply to all its carts, as its one table of imports serves them all: LOADED_CART_CHECKS
# is plain, or sanitized for a console under the sanitizers (scripts/cart_vector.py's CartChecks);
# LOADED_CART_SYMBOLS carries the carts' function names, for a host whose loader tells perf where they are.
set(LOADED_CART_CHECKS plain)
set(LOADED_CART_SYMBOLS OFF)
function(loaded_carts files_var imports_var carts)
	set(machine_flags)
	if(PICOPICO_HOST_32BIT)
		set(machine EM_386)
		set(machine_flags -m32)
	elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
		set(machine EM_X86_64)
	elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
		set(machine EM_AARCH64)
	elseif(NINTENDO_3DS)
		set(machine EM_ARM)
		# the console's own (devkitPro's 3DS platform), so its calls and the cart's agree
		set(machine_flags -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft)
	else()
		message(FATAL_ERROR "no cart machine for ${CMAKE_SYSTEM_PROCESSOR}")
	endif()
	# the NDK's clang takes its target and system from flags CMake gives its own compiles but not these commands
	if(ANDROID)
		list(APPEND machine_flags --target=${CMAKE_C_COMPILER_TARGET} --sysroot=${CMAKE_SYSROOT})
	endif()
	if(LOADED_CART_CHECKS STREQUAL "sanitized")
		# AddressSanitizer's instrumentation needs module constructors, which a loaded image doesn't run, so only
		# UndefinedBehaviorSanitizer checks a cart; the define keeps the runtime's inline functions marking the arena
		# for the console's AddressSanitizer, as they do in the runtime itself
		set(check_flags -fsanitize=undefined -D__SANITIZE_ADDRESS__)
	elseif(LOADED_CART_CHECKS STREQUAL "plain")
		set(check_flags)
	else()
		message(FATAL_ERROR "LOADED_CART_CHECKS is plain or sanitized, not ${LOADED_CART_CHECKS}")
	endif()
	set(symbols_flag)
	if(LOADED_CART_SYMBOLS)
		set(symbols_flag --symbols)
	endif()
	set(dir ${CMAKE_CURRENT_BINARY_DIR}/carts)
	file(MAKE_DIRECTORY ${dir})
	file(GLOB headers ${PICOPICO_DIR}/lua-but-worse/rt/*.h ${PICOPICO_DIR}/src/console_api.h)
	set(imports ${CMAKE_CURRENT_BINARY_DIR}/cart_imports.c)
	if(NOT TARGET cart_imports_generated)
		add_custom_command(OUTPUT ${imports} ${dir}/abi
			COMMAND ${PYTHON3} scripts/cart_vector.py --imports ${imports} --machine ${machine} --checks ${LOADED_CART_CHECKS}
				--abi-out ${dir}/abi
			WORKING_DIRECTORY ${PICOPICO_DIR}
			DEPENDS ${PICOPICO_DIR}/scripts/cart_vector.py ${headers}
			VERBATIM)
		add_custom_target(cart_imports_generated DEPENDS ${imports} ${dir}/abi)
	endif()
	list(TRANSFORM LBW_INCLUDE_DIRS PREPEND -I OUTPUT_VARIABLE includes)
	set(files)
	foreach(cart ${carts})
		native_cart_sources(cart_c ${cart})
		get_filename_component(id ${cart_c} NAME_WE)
		set(so ${dir}/${id}.so)
		set(file ${dir}/${id}.cart)
		if(NOT TARGET loaded_cart_${id})
			add_custom_command(OUTPUT ${file}
				COMMAND ${CMAKE_C_COMPILER} -std=gnu11 -Os -fPIC -fvisibility=hidden -fno-stack-protector -fno-plt -mgeneral-regs-only
					-ffunction-sections -fdata-sections ${machine_flags} ${check_flags} ${includes} -c ${cart_c} -o ${so}.o
				COMMAND ${CMAKE_C_COMPILER} ${machine_flags} -shared -nostdlib -Wl,-z,now -Wl,--gc-sections -Wl,-Bsymbolic
					-Wl,-z,noseparate-code -Wl,-z,max-page-size=16 -Wl,-e,cart_exports -Wl,--undefined=cart_assets
					${so}.o -o ${so}
				COMMAND ${PYTHON3} ${PICOPICO_DIR}/scripts/cart_file.py --loaded --checks ${LOADED_CART_CHECKS}
					${symbols_flag} --elf ${so} --out ${file}
				DEPENDS ${cart_c} ${headers} ${PICOPICO_DIR}/scripts/cart_file.py ${PICOPICO_DIR}/scripts/cart_vector.py
				VERBATIM)
			add_custom_target(loaded_cart_${id} DEPENDS ${file})
		endif()
		list(APPEND files ${file})
	endforeach()
	set(${files_var} ${files} PARENT_SCOPE)
	set(${imports_var} ${imports} PARENT_SCOPE)
endfunction()

# The games the listed carts make (scripts/games.py plan): in out_var every cart to build, the entries of the games
# named, then the other carts of their games' directories. games is all, or the games' ids separated by commas. Given
# a plan file, games_manifest can list the games once the carts are compiled.
function(cart_games out_var plan games)
	set(plan_args)
	if(plan)
		set(plan_args --plan ${plan})
	endif()
	execute_process(COMMAND ${PYTHON3} scripts/games.py plan ${plan_args} --games ${games} ${ARGN}
		WORKING_DIRECTORY ${PICOPICO_DIR} OUTPUT_VARIABLE carts COMMAND_ERROR_IS_FATAL ANY)
	# a cart put in a game's directory, or taken out, changes what there is to build; what the carts say doesn't
	set(watched ${PICOPICO_DIR}/scripts/games.py)
	foreach(cart ${carts})
		get_filename_component(cart_path ${cart} ABSOLUTE BASE_DIR ${PICOPICO_DIR})
		get_filename_component(cart_dir ${cart_path} DIRECTORY)
		list(APPEND watched ${cart_dir})
	endforeach()
	list(REMOVE_DUPLICATES watched)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${watched})
	set(${out_var} ${carts} PARENT_SCOPE)
endfunction()

# games.txt in dir, the games cart_games planned as the compiler found them (scripts/games.py manifest), which
# catalogues and installs read; out_var is its path. The carts are all those cart_games gave.
function(games_manifest out_var dir plan)
	set(loads)
	foreach(cart ${ARGN})
		native_cart_sources(cart_c ${cart})
		string(REGEX REPLACE "\\.c$" ".loads" cart_loads ${cart_c})
		list(APPEND loads ${cart_loads})
	endforeach()
	set(games_txt ${dir}/games.txt)
	add_custom_command(OUTPUT ${games_txt}
		COMMAND ${PYTHON3} scripts/games.py manifest --plan ${plan} --loads ${GENERATED_DIR}/native --out ${games_txt}
		WORKING_DIRECTORY ${PICOPICO_DIR}
		DEPENDS ${loads} ${plan} ${PICOPICO_DIR}/scripts/games.py
		VERBATIM)
	set(${out_var} ${games_txt} PARENT_SCOPE)
endfunction()

# fills a PC console's cart store with these cart files, replacing what it held, each a cart of the game games_txt
# lists it in; for tests, which need carts installed
function(cart_store_seed store files games_txt)
	add_custom_command(OUTPUT ${store}/carts.bin
		COMMAND ${PYTHON3} ${PICOPICO_DIR}/scripts/host_store.py --store ${store} --games ${games_txt} ${files}
		DEPENDS ${files} ${games_txt} ${PICOPICO_DIR}/scripts/host_store.py ${PICOPICO_DIR}/scripts/cart_file.py
		VERBATIM)
endfunction()
