cmake_minimum_required(VERSION 3.13)

if(NOT DEFINED BACKEND)
	message(FATAL_ERROR "You must define the variable BACKEND (to either PICO, ESP32, PC, RAWDRAW, ANDROID, THREEDS or TEST)" )
endif()

if(BACKEND STREQUAL "PICO")
include(pico_sdk_import.cmake)
add_definitions(-DPICO_BACKEND)
elseif(BACKEND STREQUAL "ESP32")
add_definitions(-DESP_BACKEND)
set(EXTRA_COMPONENT_DIRS "esp")
set(COMPONENTS "esp")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
elseif(BACKEND STREQUAL "PC")
add_definitions(-DSDL_BACKEND)
elseif(BACKEND STREQUAL "RAWDRAW")
add_definitions(-DRAWDRAW_BACKEND)
elseif(BACKEND STREQUAL "WASM")
add_definitions(-DWASM_BACKEND)
elseif(BACKEND STREQUAL "ANDROID")
add_definitions(-DANDROID_BACKEND)
add_definitions(-DRAWDRAW_BACKEND)
elseif(BACKEND STREQUAL "THREEDS")
add_definitions(-DTHREEDS_BACKEND)
elseif(BACKEND STREQUAL "TEST")
add_definitions(-DTEST_BACKEND)
else()
message( SEND_ERROR "Invalid backend" )
endif()

# carts that can't live in the repository, such as ones from the BBS, as absolute paths: more games for the ESP and
# PC builds to list, and for tests when PICOPICO_TEST_EXTRA_CARTS asks. Each is a game's entry; its parts are found
# next to it (scripts/games.py).
set(EXTRA_CARTS "" CACHE STRING "more .p8 carts, each a game's entry")

set(CMAKE_C_STANDARD 11)
project(my_project C ASM)

add_compile_options(
	#	-Werror
	#-g3
        -Wno-unused-variable
)

include(scripts/native_carts.cmake)

# 32-bit x86 has pointers and rt_value the size the ESP's are, so the runtime's memory is laid out as on the board
option(PICOPICO_HOST_32BIT "Build the TEST backend for 32-bit x86 (-m32)" OFF)
if(PICOPICO_HOST_32BIT AND NOT BACKEND STREQUAL "TEST")
	message(FATAL_ERROR "PICOPICO_HOST_32BIT is for the TEST backend")
endif()

# A host build runs the game in a thread of its own (src/game_stack.c) whose stack is the ESP's game task's
# (esp/hello_world_main.c) scaled by how much bigger the host's frames are than the ESP's for the same carts and
# runtime, as -fstack-usage gives them: pointers and rt_value are twice the size on 64-bit x86, and
# AddressSanitizer pads every frame with redzones.
set(ESP_GAME_STACK_BYTES 16384)
# mode is SANITIZED or PLAIN
function(game_stack_bytes out mode)
	if(PICOPICO_HOST_32BIT AND mode STREQUAL "SANITIZED")
		set(percent 300)
	elseif(PICOPICO_HOST_32BIT AND mode STREQUAL "PLAIN")
		set(percent 160)
	elseif(mode STREQUAL "SANITIZED")
		set(percent 335)
	elseif(mode STREQUAL "PLAIN")
		set(percent 180)
	else()
		message(FATAL_ERROR "game_stack_bytes: mode is SANITIZED or PLAIN, not ${mode}")
	endif()
	math(EXPR bytes "${ESP_GAME_STACK_BYTES} * ${percent} / 100 / 16 * 16")
	set(${out} ${bytes} PARENT_SCOPE)
endfunction()

file(GLOB ALL_SOURCE_FILES CONFIGURE_DEPENDS *.c *.h esp/*.c esp/*.h)
add_custom_target(
	cppcheck
	COMMAND /usr/bin/cppcheck
	--enable=warning,performance,portability,information,missingInclude
	--language=c++
	${ALL_SOURCE_FILES}
)

if(BACKEND STREQUAL "PC")
	# every cart, picked from the menu; z / x are O / X, arrows the d-pad, p saves a screenshot
	find_package(SDL2 REQUIRED)
	file(GLOB PC_CARTS RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/carts/*.p8)
	static_game_data(game_data)
	# no float anywhere the console runs, so none can reach the ESP, whose compiler has no such switch
	set(pc_compile_options -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -mgeneral-regs-only
		-DSDL_BACKEND=1 -DSCREEN_WIDTH=128 -DSCREEN_HEIGHT=128 -DHUD_HEIGHT=12 -DW_SCREEN_WIDTH=512 -DW_SCREEN_HEIGHT=560)
	# Like the console, the PC keeps its carts as cart files in a store (a directory, src/cart_store_host.c) rather
	# than linked in, and downloads games from a catalogue of this build's own (scripts/serve_carts.py --build), or
	# has them put there by scripts/install_game.py --store. The store starts empty, like a new console's.
	set(pc_games_plan ${CMAKE_CURRENT_BINARY_DIR}/games.json)
	cart_games(pc_carts ${pc_games_plan} all ${PC_CARTS} ${EXTRA_CARTS})
	loaded_carts(host_carts cart_imports "${pc_carts}")
	games_manifest(pc_games_txt ${CMAKE_CURRENT_BINARY_DIR}/carts ${pc_games_plan} ${pc_carts})
	add_custom_target(host_carts ALL DEPENDS ${host_carts} ${pc_games_txt})
	set(store_dir ${CMAKE_CURRENT_BINARY_DIR}/store)

	add_executable(pc_pico src/entrypoint.c src/native_cart_loaded.c src/cart_code_host.c ${cart_imports} ${LBW_RUNTIME})
	add_dependencies(pc_pico static_game_data)
	game_stack_bytes(pc_game_stack SANITIZED)
	target_compile_definitions(pc_pico PRIVATE HOST_STORE PICOPICO_STORE_DIR="${store_dir}" GAME_STACK_BYTES=${pc_game_stack})
	find_package(Threads REQUIRED)
	target_link_libraries(pc_pico PRIVATE z Threads::Threads)
	target_compile_options(pc_pico PRIVATE ${pc_compile_options})
	target_link_options(pc_pico PRIVATE -fsanitize=address,undefined)
	target_include_directories(pc_pico PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${LBW_INCLUDE_DIRS} ${GENERATED_DIR})
	target_link_libraries(pc_pico PRIVATE SDL2::SDL2 m)
	if(APPLE)
		add_custom_command(TARGET pc_pico POST_BUILD COMMAND codesign -s - ./pc_pico)
	endif()

elseif(BACKEND STREQUAL "ESP32")
	# some day i'll figure out how to merge the 2 projects

elseif(BACKEND STREQUAL "THREEDS")
	# Built with devkitPro's toolchain (scripts/3ds_build.py runs it in docker). Like a PC, the 3DS keeps its carts
	# as cart files in a store, a directory on its SD card, and downloads games from a catalogue of this build's own
	# (scripts/serve_carts.py --build), or has them copied there; carts run from memory the kernel makes runnable.
	file(GLOB THREEDS_CARTS RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/carts/*.p8)
	static_game_data(game_data)
	set(threeds_games_plan ${CMAKE_CURRENT_BINARY_DIR}/games.json)
	cart_games(threeds_carts ${threeds_games_plan} all ${THREEDS_CARTS} ${EXTRA_CARTS})
	loaded_carts(threeds_cart_files cart_imports "${threeds_carts}")
	games_manifest(threeds_games_txt ${CMAKE_CURRENT_BINARY_DIR}/carts ${threeds_games_plan} ${threeds_carts})
	add_custom_target(threeds_carts ALL DEPENDS ${threeds_cart_files} ${threeds_games_txt})

	add_executable(picopico src/3ds_entrypoint.c src/native_cart_loaded.c ${cart_imports} ${LBW_RUNTIME})
	add_dependencies(picopico static_game_data)
	# the console's level, as the ESP's (esp/CMakeLists.txt), and its asserts kept, which devkitPro's release flags
	# turn off: they're how the console stops on a bug, and some do work besides; an SD card has room for far more
	# than the PC's default
	target_compile_options(picopico PRIVATE -O2 -g -UNDEBUG -DSCREEN_WIDTH=128 -DSCREEN_HEIGHT=128 -DHUD_HEIGHT=12)
	target_compile_definitions(picopico PRIVATE THREEDS_BACKEND PICOPICO_STORE_DIR="sdmc:/3ds/picopico/carts"
		HOST_STORE_DEFAULT_KB=262144)
	target_include_directories(picopico PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${LBW_INCLUDE_DIRS} ${GENERATED_DIR})
	find_package(ZLIB REQUIRED)
	target_link_libraries(picopico PRIVATE ZLIB::ZLIB m)
	ctr_generate_smdh(${CMAKE_CURRENT_BINARY_DIR}/picopico.smdh NAME "picopico" DESCRIPTION "PICO-8 carts, compiled"
		AUTHOR "David Ventura" ICON ${CMAKE_SOURCE_DIR}/artifacts/3ds_icon.png)
	ctr_create_3dsx(picopico SMDH ${CMAKE_CURRENT_BINARY_DIR}/picopico.smdh)

elseif(BACKEND STREQUAL "ANDROID")
	set(APPNAME "cnfgtest")
	# setting vars before `add_subdirectory` is important
	# TODO generic vars
	SET(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -ffunction-sections -Os -fdata-sections -Wall -fvisibility=hidden -std=c++11")

	add_library("${APPNAME}" SHARED
		src/generated/static_game_data.h
		src/entrypoint.cpp
		rawdrawandroid/android_native_app_glue.c
		)


	SET(ANDROIDVERSION "30")
	SET(ANDROIDTARGET "${ANDROIDVERSION}")
	set(LABEL "${APPNAME}")
	if(NOT DEFINED ANDROIDSDK)
		set(ANDROIDSDK "/home/david/AndroidCrap")
	endif()
	set(NDK "${ANDROIDSDK}/ndk/21.3.6528147")

	SET(OS_NAME "linux-x86_64")
	set(PACKAGENAME "org.yourorg.${APPNAME}")
	SET(CC_ARM64 "${NDK}/toolchains/llvm/prebuilt/${OS_NAME}/bin/aarch64-linux-android${ANDROIDVERSION}-clang")
	SET(BUILD_TOOLS "${ANDROIDSDK}/build-tools/30.0.2")
	SET(AAPT "${BUILD_TOOLS}/aapt")
	SET(ADB "${ANDROIDSDK}/platform-tools/adb")
	SET(KEYSTOREFILE "${CMAKE_CURRENT_SOURCE_DIR}/rawdrawandroid/my-release-key.keystore")
	SET(STOREPASS "password")
	SET(ALIASNAME "standkey")
	SET(DNAME "CN=example.com, OU=ID, O=Example, L=Doe, S=John, C=GB")
	SET(APKFILE "${APPNAME}.apk")
	#SET(CC_ARM32 "${NDK}/toolchains/llvm/prebuilt/${OS_NAME}/bin/armv7a-linux-androideabi${ANDROIDVERSION}-clang")
	#SET(CC_x86 "${NDK}/toolchains/llvm/prebuilt/${OS_NAME}/bin/i686-linux-android${ANDROIDVERSION}-clang")
	#SET(CC_x86_64 "${NDK}/toolchains/llvm/prebuilt/${OS_NAME}/bin/x86_64-linux-android${ANDROIDVERSION}-clang")

	set(CMAKE_C_COMPILER "${CC_ARM64}")


	target_link_libraries("${APPNAME}"
		-Wl,--gc-sections -Wl,-Map=output.map
		-s
		-static-libstdc++
		-lm -lGLESv3 -lEGL -landroid -llog 
		-lOpenSLES
		-shared -uANativeActivity_onCreate
		)

	target_include_directories("${APPNAME}" PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}
		rawdrawandroid
		rawdrawandroid/rawdraw
		${NDK}/toolchains/llvm/prebuilt/${OS_NAME}/sysroot/usr/include
		${NDK}/toolchains/llvm/prebuilt/${OS_NAME}/sysroot/usr/include/android
		)

	target_compile_options("${APPNAME}" PRIVATE -DRAWDRAW_BACKEND=1 -DANDROID_BACKEND=1 -DSCREEN_WIDTH=128 -DSCREEN_HEIGHT=128 -DHUD_HEIGHT=12 -DAPPNAME="cnfgtest" -DANDROIDVERSION=${ANDROIDVERSION} -DANDROID)

	add_custom_target(render_xml ALL
		COMMAND PACKAGENAME=${PACKAGENAME} ANDROIDVERSION=${ANDROIDVERSION} ANDROIDTARGET=${ANDROIDTARGET} APPNAME=${APPNAME} LABEL=${LABEL} envsubst '$$ANDROIDTARGET $$ANDROIDVERSION $$APPNAME $$PACKAGENAME $$LABEL' < "${CMAKE_CURRENT_SOURCE_DIR}/rawdrawandroid/AndroidManifest.xml.template" > AndroidManifest.xml
		)

	add_custom_command(
		OUTPUT "${KEYSTOREFILE}"
		COMMAND keytool -genkey -v -keystore ${KEYSTOREFILE} -alias ${ALIASNAME} -keyalg RSA -keysize 2048 -validity 10000 -storepass ${STOREPASS} -keypass ${STOREPASS} -dname ${DNAME}
		)

	# are you supposed to have a full shell script in here
	add_custom_target(makeapk ALL
		BYPRODUCTS "${APKFILE}"
		BYPRODUCTS "${APKFILE}.idsig"
		BYPRODUCTS "activity_name"
		DEPENDS "${KEYSTOREFILE}"
		COMMAND mkdir -p makecapk/assets makecapk/lib/arm64-v8a/
		COMMAND cp "${CMAKE_CURRENT_BINARY_DIR}/lib${APPNAME}.so" makecapk/lib/arm64-v8a/
		COMMAND cp -r "${CMAKE_CURRENT_SOURCE_DIR}/rawdrawandroid/Sources/assets/*" makecapk/assets
		COMMAND rm -rf temp.apk
		COMMAND ${AAPT} package -f -F temp.apk -I ${ANDROIDSDK}/platforms/android-${ANDROIDVERSION}/android.jar -M AndroidManifest.xml -S "${CMAKE_CURRENT_SOURCE_DIR}/rawdrawandroid/Sources/res" -A makecapk/assets -v --target-sdk-version ${ANDROIDTARGET}
		COMMAND unzip -o temp.apk -d makecapk
		COMMAND rm -rf makecapk.apk
		COMMAND cd makecapk && zip -D5r ../makecapk.apk . && zip -D0r ../makecapk.apk ./resources.arsc ./AndroidManifest.xml
		COMMAND rm -rf ${APKFILE}
		COMMAND ${BUILD_TOOLS}/zipalign -p -v 4 makecapk.apk ${APKFILE}
		# #Using the apksigner in this way is only required on Android 30+
		COMMAND ${BUILD_TOOLS}/apksigner sign --key-pass pass:${STOREPASS} --ks-pass pass:${STOREPASS} --ks ${KEYSTOREFILE} ${APKFILE}
		COMMAND ${AAPT} dump badging ${APKFILE} | grep "launchable-activity" | cut -f 2 -d"'" >activity_name
		)
	add_dependencies(makeapk "${APPNAME}")

	add_custom_target(run
		DEPENDS ${APKFILE}
		COMMAND ${ADB} install -r ${APKFILE}
		COMMAND ${ADB} shell am start -n ${PACKAGENAME}/android.app.NativeActivity
		# TODO: android.app.NativeActivity is actually $(cat activity_name)
	)
	add_dependencies(run makeapk)

elseif(BACKEND STREQUAL "RAWDRAW")
	add_executable(rawdraw_pico
		src/generated/static_game_data.h
		src/entrypoint.c
		~/git/lua-but-worse/fix32.c
		#~/git/lua-but-worse/lua.c
		#~/git/lua-but-worse/lua_math.c
		#~/git/lua-but-worse/lua_table.c
		)

	add_subdirectory(lua)
	target_link_libraries(rawdraw_pico
		asound
		m
		Xext
		GL
		dl
		X11
		Xinerama
		my_lua_lib
		)

	target_include_directories(rawdraw_pico PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}
		rawdraw
		#/home/david/git/lua-but-worse/
		/home/david/git/PicoPico/lua/
		)

	SET(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -pg -fsingle-precision-constant -Wall -Wno-unused-parameter -Wshadow -Wundef -fsanitize=address -Wmissing-field-initializers -g")
	#SET(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -pg -lX11 -lpthread -lXinerama -lXext -lGL -g -lm -ldl")
	SET(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -pg")
	SET(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -pg")
	target_compile_options(rawdraw_pico PRIVATE -c -DRAWDRAW_BACKEND=1 -DLUA_USE_LINUX=1 -DW_SCREEN_HEIGHT=512 -DW_SCREEN_WIDTH=512 -DSCREEN_WIDTH=128 -DSCREEN_HEIGHT=128 -DHUD_HEIGHT=12)
	target_link_options(rawdraw_pico PRIVATE -rdynamic)
	add_compile_options(
		-g3
		-fsingle-precision-constant
		)
elseif(BACKEND STREQUAL "WASM")
       set(CMAKE_AR "emar")
       set(CMAKE_FLAGS "-s")
       set(CMAKE_C_COMPILER "em")
		SET(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DWASM -O2 -sWARN_ON_UNDEFINED_SYMBOLS=0")
       add_executable(pico.js
               src/generated/static_game_data.h
               src/wasm_entrypoint.cpp
               )
       
       target_link_libraries(pico.js
               )

       target_include_directories(pico.js PUBLIC
               ${CMAKE_CURRENT_SOURCE_DIR}
               rawdraw
               )

       target_compile_options(pico.js PRIVATE -DWASM_BACKEND=1 -DSCREEN_WIDTH=128 -DSCREEN_HEIGHT=128 -DHUD_HEIGHT=12 -DWASM )
			 #target_link_options(pico.wasm  PRIVATE -Wl,--whole-archive  -Wl,--lto-O3 -Wl,--no-entry -Wl,--allow-undefined -Wl,--import-memory)
			 #target_link_options(pico.wasm  PRIVATE -Wl,--whole-archive  -Wl,--lto-O3 -Wl,--no-entry -Wl,--allow-undefined -Wl,--import-memory)
elseif(BACKEND STREQUAL "TEST")
	if(PICOPICO_HOST_32BIT)
		include(CheckCSourceCompiles)
		set(CMAKE_REQUIRED_FLAGS -m32)
		set(CMAKE_REQUIRED_LINK_OPTIONS -m32)
		set(CMAKE_REQUIRED_LIBRARIES z)
		check_c_source_compiles("#include <stdio.h>\n#include <zlib.h>\nint main(void) { return zlibVersion()[0]; }"
			HOST_32BIT_COMPILES)
		if(NOT HOST_32BIT_COMPILES)
			message(FATAL_ERROR "gcc -m32 can't build here: it needs gcc's 32-bit support with the 32-bit C library, "
				"and 32-bit zlib (on Debian or Ubuntu, apt install gcc-multilib lib32z1-dev)")
		endif()
		# position-independent i386 code finds its own address through thunk functions that objects share, which a
		# cart's object no longer reaches once link_static_carts makes its symbols local
		add_compile_options(-m32 -fno-pie)
		add_link_options(-m32 -no-pie)
	endif()
	# one executable per cart: host builds link the cart's C statically, so carts can't share an executable
	file(GLOB TEST_CARTS RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/carts/*.p8)
	# dice stops on a bug of its own (it indexes a nil value), which says nothing about the engine
	list(REMOVE_ITEM TEST_CARTS carts/dice.p8)
	# some take minutes to compile, and every executable links every cart, so they're built only when asked for
	option(PICOPICO_TEST_EXTRA_CARTS "Also build and test the EXTRA_CARTS" OFF)
	if(PICOPICO_TEST_EXTRA_CARTS)
		list(APPEND TEST_CARTS ${EXTRA_CARTS})
	endif()
	# the parts the carts' load() calls find, linked in beside them
	cart_games(test_linked_carts "" all ${TEST_CARTS})
	static_game_data(game_data)
	# sanitizers make the carts' generated C slow to compile, so they're for a thorough run, not every one
	option(PICOPICO_SANITIZE "Build the tests with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
	set(test_sanitizers $<$<BOOL:${PICOPICO_SANITIZE}>:-fsanitize=address,undefined>)
	if(PICOPICO_SANITIZE)
		game_stack_bytes(test_game_stack SANITIZED)
	else()
		game_stack_bytes(test_game_stack PLAIN)
	endif()
	find_package(Threads REQUIRED)
	# the console's levels, the engine and runtime for speed and the carts' C for size (esp/CMakeLists.txt), so what
	# a host build measures predicts the board
	set(test_compile_options -g -O2 -fno-omit-frame-pointer ${test_sanitizers} -mgeneral-regs-only
		-DTEST_BACKEND=1 -DSCREEN_WIDTH=128 -DSCREEN_HEIGHT=128 -DHUD_HEIGHT=12)
	set(test_cart_compile_options ${test_compile_options} -Os)

	enable_testing()
	add_executable(test_console_calls tests/test_console_calls.c src/native_cart_static.c ${LBW_RUNTIME})
	link_static_carts(test_console_calls test "${test_linked_carts}" ${test_cart_compile_options})
	add_dependencies(test_console_calls static_game_data)
	target_compile_options(test_console_calls PRIVATE ${test_compile_options})
	target_link_options(test_console_calls PRIVATE ${test_sanitizers})
	target_include_directories(test_console_calls PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${LBW_INCLUDE_DIRS} ${GENERATED_DIR})
	target_link_libraries(test_console_calls PRIVATE z m)
	add_test(NAME test_console_calls COMMAND test_console_calls)
	set_tests_properties(test_console_calls PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)
	# a few games again as cart files, loaded into RAM from a store as the PC console does; tests/carts/mc_title.p8
	# is a game of several carts
	set(LOADED_TEST_CARTS carts/hello-world.p8 carts/celeste.p8 carts/terranova.p8 tests/carts/mc_title.p8)
	set(loaded_games_plan ${CMAKE_CURRENT_BINARY_DIR}/games.json)
	cart_games(loaded_test_all ${loaded_games_plan} all ${LOADED_TEST_CARTS})
	loaded_carts(loaded_test_carts loaded_test_imports "${loaded_test_all}")
	games_manifest(loaded_games_txt ${CMAKE_CURRENT_BINARY_DIR}/carts ${loaded_games_plan} ${loaded_test_all})
	set(loaded_test_store ${CMAKE_CURRENT_BINARY_DIR}/loaded_store)
	cart_store_seed(${loaded_test_store} "${loaded_test_carts}" ${loaded_games_txt})
	add_custom_target(loaded_test_store ALL DEPENDS ${loaded_test_store}/carts.txt)
	# the same games as a catalogue, read back and installed as the store screens would
	set(catalogue_export ${CMAKE_CURRENT_BINARY_DIR}/catalogue_export)
	add_custom_command(OUTPUT ${catalogue_export}/stamp
		COMMAND ${CMAKE_COMMAND} -E rm -rf ${catalogue_export}
		COMMAND ${PYTHON3} ${CMAKE_SOURCE_DIR}/scripts/serve_carts.py --build ${CMAKE_CURRENT_BINARY_DIR} --export ${catalogue_export}
		COMMAND ${CMAKE_COMMAND} -E touch ${catalogue_export}/stamp
		DEPENDS ${loaded_test_carts} ${loaded_games_txt} ${CMAKE_CURRENT_BINARY_DIR}/carts/abi ${CMAKE_SOURCE_DIR}/scripts/serve_carts.py
		VERBATIM)
	add_custom_target(catalogue_export DEPENDS ${catalogue_export}/stamp)
	add_executable(test_catalogue tests/test_catalogue.c src/native_cart_loaded.c src/cart_code_host.c ${loaded_test_imports} ${LBW_RUNTIME})
	add_dependencies(test_catalogue static_game_data catalogue_export)
	target_compile_options(test_catalogue PRIVATE ${test_compile_options})
	target_compile_definitions(test_catalogue PRIVATE HOST_STORE PICOPICO_STORE_DIR="${loaded_test_store}"
		CATALOGUE_EXPORT="${catalogue_export}" CATALOGUE_BUILD="${CMAKE_CURRENT_BINARY_DIR}"
		SERVE_CARTS="${CMAKE_SOURCE_DIR}/scripts/serve_carts.py")
	target_link_options(test_catalogue PRIVATE ${test_sanitizers})
	target_include_directories(test_catalogue PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${LBW_INCLUDE_DIRS} ${GENERATED_DIR})
	target_link_libraries(test_catalogue PRIVATE z m)
	add_test(NAME test_catalogue COMMAND test_catalogue)
	set_tests_properties(test_catalogue PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)
	# the ESP's cart store over a partition in RAM: its directory, placing carts in gaps, and games
	add_executable(test_esp_cart_store tests/test_esp_cart_store.c esp/cart_store.c)
	target_compile_options(test_esp_cart_store PRIVATE ${test_compile_options})
	target_link_options(test_esp_cart_store PRIVATE ${test_sanitizers})
	target_include_directories(test_esp_cart_store PRIVATE ${CMAKE_SOURCE_DIR}/tests/esp_stubs ${CMAKE_SOURCE_DIR}/esp
		${CMAKE_SOURCE_DIR}/src)
	add_test(NAME test_esp_cart_store COMMAND test_esp_cart_store)
	set_tests_properties(test_esp_cart_store PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)
	# the perf report's accounting, as the host backends keep it (wall time) and as the ESP does (cpu time too)
	foreach(variant host esp)
		set(test_name test_frame_report_${variant})
		add_executable(${test_name} tests/test_frame_report.c)
		target_compile_options(${test_name} PRIVATE ${test_compile_options})
		if(variant STREQUAL "esp")
			target_compile_definitions(${test_name} PRIVATE ESP_BACKEND)
		endif()
		target_link_options(${test_name} PRIVATE ${test_sanitizers})
		target_include_directories(${test_name} PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
		add_test(NAME ${test_name} COMMAND ${test_name})
		set_tests_properties(${test_name} PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)
	endforeach()
	add_test(NAME test_games COMMAND ${PYTHON3} -m unittest -q test_games WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
	add_test(NAME test_fetch_game COMMAND ${PYTHON3} -m unittest -q test_fetch_game WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
	add_test(NAME test_cart_title COMMAND ${PYTHON3} -m unittest -q test_cart_title WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
	add_test(NAME test_profile_symbols COMMAND ${PYTHON3} -m unittest -q test_profile_symbols
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
	add_test(NAME test_profile_stacks COMMAND ${PYTHON3} -m unittest -q test_profile_stacks
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
	add_test(NAME test_crash_report COMMAND ${PYTHON3} -m unittest -q test_crash_report
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
	add_test(NAME test_bench_board COMMAND ${PYTHON3} -m unittest -q test_bench_board
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
	foreach(cart ${LOADED_TEST_CARTS})
		native_cart_sources(cart_c ${cart})
		get_filename_component(id ${cart_c} NAME_WE)
		set(test_name test_loaded_${id})
		add_executable(${test_name} tests/test_native_cart.c src/native_cart_loaded.c src/cart_code_host.c ${loaded_test_imports} ${LBW_RUNTIME})
		add_dependencies(${test_name} static_game_data loaded_test_store)
		target_compile_options(${test_name} PRIVATE ${test_compile_options})
		target_compile_definitions(${test_name} PRIVATE CART_ID="${id}" HOST_STORE PICOPICO_STORE_DIR="${loaded_test_store}"
			GAME_STACK_BYTES=${test_game_stack})
		target_link_options(${test_name} PRIVATE ${test_sanitizers})
		target_include_directories(${test_name} PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${LBW_INCLUDE_DIRS} ${GENERATED_DIR})
		target_link_libraries(${test_name} PRIVATE z m Threads::Threads)
		add_test(NAME ${test_name} COMMAND ${test_name})
		set_tests_properties(${test_name} PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)
	endforeach()
	# a cart that recurses without end, under the player
	set(overflow_cart tests/carts/stack_overflow.p8)
	native_cart_sources(overflow_c ${overflow_cart})
	get_filename_component(overflow_id ${overflow_c} NAME_WE)
	add_executable(play_stack_overflow tests/play.c src/native_cart_static.c ${LBW_RUNTIME})
	link_static_carts(play_stack_overflow test ${overflow_cart} ${test_compile_options})
	add_dependencies(play_stack_overflow static_game_data)
	target_compile_options(play_stack_overflow PRIVATE ${test_compile_options} -DCART_ID="${overflow_id}")
	target_compile_definitions(play_stack_overflow PRIVATE GAME_STACK_BYTES=${test_game_stack})
	target_link_options(play_stack_overflow PRIVATE ${test_sanitizers})
	target_include_directories(play_stack_overflow PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${LBW_INCLUDE_DIRS}
		${GENERATED_DIR})
	target_link_libraries(play_stack_overflow PRIVATE z m Threads::Threads)
	add_test(NAME test_stack_overflow COMMAND ${CMAKE_COMMAND} -DPLAYER=$<TARGET_FILE:play_stack_overflow>
		-P ${CMAKE_SOURCE_DIR}/tests/expect_stack_overflow.cmake)
	set_tests_properties(test_stack_overflow PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)
	foreach(cart ${TEST_CARTS})
		get_filename_component(cart_name ${cart} NAME_WE)
		string(REPLACE "-" "_" cart_name ${cart_name})
		set(test_name test_native_${cart_name})
		add_executable(${test_name} tests/test_native_cart.c src/native_cart_static.c ${LBW_RUNTIME})
		# every cart, so one can load() another
		link_static_carts(${test_name} test "${test_linked_carts}" ${test_cart_compile_options})
		# carts' assets are zlib streams
		target_link_libraries(${test_name} PRIVATE z)
		add_test(NAME ${test_name} COMMAND ${test_name})
		set_tests_properties(${test_name} PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)

		# the same cart under tests/play.c: scripted input and screenshots
		set(play_name play_${cart_name})
		add_executable(${play_name} tests/play.c src/native_cart_static.c ${LBW_RUNTIME})
		link_static_carts(${play_name} test "${test_linked_carts}" ${test_cart_compile_options})
		# carts' assets are zlib streams
		target_link_libraries(${play_name} PRIVATE z)

		native_cart_sources(cart_c ${cart})
		get_filename_component(cart_id ${cart_c} NAME_WE)
		foreach(exe ${test_name} ${play_name})
			add_dependencies(${exe} static_game_data)
			target_compile_options(${exe} PRIVATE ${test_compile_options} -DCART_ID="${cart_id}")
			target_compile_definitions(${exe} PRIVATE GAME_STACK_BYTES=${test_game_stack})
			target_link_options(${exe} PRIVATE ${test_sanitizers})
			target_include_directories(${exe} PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${LBW_INCLUDE_DIRS} ${GENERATED_DIR})
			target_link_libraries(${exe} PRIVATE m Threads::Threads)
		endforeach()
	endforeach()
	# the console's menu, from the top of the list into a game and back again
	add_test(NAME test_launcher_returns COMMAND ${CMAKE_COMMAND} -DPLAYER=$<TARGET_FILE:play_celeste>
		-DOUT=${CMAKE_CURRENT_BINARY_DIR}/launcher_returns -P ${CMAKE_SOURCE_DIR}/tests/expect_launcher_returns.cmake)
	set_tests_properties(test_launcher_returns PROPERTIES ENVIRONMENT ASAN_OPTIONS=verify_asan_link_order=0)
endif()
