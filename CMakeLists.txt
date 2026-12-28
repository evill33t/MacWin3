cmake_minimum_required(VERSION 3.25)
project(MacWin3 LANGUAGES CXX OBJCXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wno-unused-parameter")
set(CMAKE_OBJCXX_FLAGS "${CMAKE_OBJCXX_FLAGS} -Wall -fobjc-arc")

find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB SPECS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/spec/*.spec)
set(GEN ${CMAKE_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN})
add_custom_command(OUTPUT ${GEN}/spec_tables.inc
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/genspec.py ${GEN}/spec_tables.inc
  DEPENDS ${SPECS} ${CMAKE_SOURCE_DIR}/tools/genspec.py VERBATIM)
add_custom_target(spec DEPENDS ${GEN}/spec_tables.inc)

function(mw_lib name)
  file(GLOB SRC CONFIGURE_DEPENDS ${ARGN})
  add_library(${name} OBJECT ${SRC})
  target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src ${GEN})
  add_dependencies(${name} spec)
endfunction()
set(S ${CMAKE_SOURCE_DIR}/src)
mw_lib(mw_core ${S}/common/*.cpp ${S}/core/*.cpp)
mw_lib(mw_kernel ${S}/kernel/*.cpp ${S}/kernel/*.mm)
mw_lib(mw_gdi ${S}/gdi/*.cpp ${S}/gdi/*.mm)
mw_lib(mw_user ${S}/user/*.cpp ${S}/user/*.mm)
mw_lib(mw_ext ${S}/ext/*.cpp ${S}/ext/*.mm)
mw_lib(mw_platform ${S}/platform/*.cpp ${S}/platform/mac/*.mm ${S}/platform/headless/*.cpp ${S}/platform/headless/*.mm)

file(GLOB APP_SRC CONFIGURE_DEPENDS ${S}/app/*.mm ${S}/app/*.cpp)
add_executable(macwin3 ${APP_SRC})
target_include_directories(macwin3 PRIVATE ${S})
target_link_libraries(macwin3 PRIVATE mw_core mw_kernel mw_gdi mw_user mw_ext mw_platform
  "-framework Cocoa" "-framework QuartzCore" "-framework CoreText" "-framework AudioToolbox" "-framework AVFoundation"
  "-framework CoreAudio" "-framework CoreMIDI" "-framework UniformTypeIdentifiers" "-framework Quartz"
  "-framework IOSurface" "-framework Metal")

# ---- tests: "ninja tests" builds them, tests/run_all.sh runs everything ----
set(FRAMEWORKS "-framework Cocoa" "-framework QuartzCore" "-framework CoreText" "-framework AudioToolbox"
  "-framework AVFoundation" "-framework CoreAudio" "-framework CoreMIDI" "-framework UniformTypeIdentifiers"
  "-framework Quartz" "-framework IOSurface" "-framework Metal")
enable_testing()
add_custom_target(tests)
# The project folder is the current directory because some tests look for local/apps. What a test writes goes into a
# folder of its own in the build folder, or a temporary one. The arguments that say so are the same as in run_all.sh.
set(TEST_OUT ${CMAKE_BINARY_DIR}/test-out)
set(gdi_test_ARGS ${TEST_OUT}/gdi_test)
set(text_test_ARGS ${TEST_OUT}/text_test)
set(theme_sheet_ARGS ${TEST_OUT}/theme_sheet)
set(controls_test_ARGS --container ${TEST_OUT}/controls_test)
set(mm_test_ARGS all ${TEST_OUT}/mm_test)
function(mw_test name source)
  add_executable(${name} EXCLUDE_FROM_ALL ${source})
  target_include_directories(${name} PRIVATE ${S} ${GEN})
  target_link_libraries(${name} PRIVATE ${ARGN} ${FRAMEWORKS})
  file(MAKE_DIRECTORY ${TEST_OUT}/${name})
  add_test(NAME ${name} COMMAND ${name} ${${name}_ARGS} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT MACWIN3_NOSOUND=1)
  add_dependencies(tests ${name})
endfunction()
set(ALL mw_core mw_kernel mw_gdi mw_user mw_ext mw_platform)
mw_test(cpu_test tests/cpu_test.cpp mw_core)
mw_test(dos_test tests/dos_test.cpp mw_core)
mw_test(ne_test tests/ne_test.cpp mw_core mw_kernel)
mw_test(ext_test tests/ext_test.cpp mw_core mw_kernel)
mw_test(gdi_test tests/gdi_test.cpp mw_core mw_kernel mw_gdi)
mw_test(text_test tests/text_test.mm mw_core mw_kernel mw_gdi mw_platform)
mw_test(controls_test tests/controls_test.mm ${ALL})
mw_test(user_api_test tests/user_api_test.mm ${ALL})
mw_test(tasks_test tests/tasks_test.mm ${ALL})
mw_test(shell_commdlg_test tests/shell_commdlg_test.mm ${ALL})
mw_test(theme_sheet tests/theme_sheet.mm)
mw_test(mm_test tests/mm_test.cpp ${ALL})
add_test(NAME packaging COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/packaging_test.py --bin $<TARGET_FILE:macwin3>
  --out ${TEST_OUT}/packaging)
# These bring their own stand-ins for the rest, so they get single files instead of whole modules.
function(mw_test_files name)
  list(TRANSFORM ARGN PREPEND ${S}/)
  target_sources(${name} PRIVATE ${ARGN})
endfunction()
mw_test_files(dos_test kernel/dos.cpp kernel/dosfile.cpp kernel/fileapi.cpp kernel/hostinfo.cpp kernel/profile.cpp
  kernel/vfs.cpp)
mw_test_files(ne_test platform/platform.cpp platform/mainwait.cpp)
mw_test_files(ext_test platform/platform.cpp platform/mainwait.cpp ext/keyboard.cpp ext/keylayout.cpp ext/system.cpp
  ext/sound.cpp ext/comm.cpp ext/toolhelp.cpp ext/lzexpand.cpp ext/ver.cpp ext/win87em.cpp ext/tonegen.cpp
  ext/mm_audio.mm ext/mm_mixer.cpp ext/mm_service.cpp platform/keymap.cpp)
mw_test_files(gdi_test platform/platform.cpp platform/mainwait.cpp platform/mac/theme.mm)
mw_test_files(theme_sheet platform/mac/theme.mm)
