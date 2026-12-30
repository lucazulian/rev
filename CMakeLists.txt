cmake_minimum_required(VERSION 3.20)
project(rev C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(REV_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. 'address,undefined'")
set(REV_RENDERER "AUTO" CACHE STRING "AUTO, METAL or OPENGL")
# OFF builds the layers that need no window and their tests only: no SDL3, FreeType or
# HarfBuzz is looked for. For machines without them (the Linux job on GitHub).
option(REV_APP "Build the application, its window and its renderer" ON)

add_compile_definitions(_POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE _DEFAULT_SOURCE)
add_compile_options(-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes
                    -Wno-unused-parameter -fno-omit-frame-pointer)
if(REV_SANITIZE)
  add_compile_options(-fsanitize=${REV_SANITIZE} -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${REV_SANITIZE})
endif()

# An optimised build without sanitizers is the one people run, on input from outside: the
# checks the compiler and the linker give for nothing. _FORTIFY_SOURCE needs optimisation;
# some compilers define it themselves, hence the -U.
if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$" AND NOT REV_SANITIZE)
  add_compile_options(-fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  include(CheckPIESupported)
  check_pie_supported(LANGUAGES C)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_link_options(-Wl,-z,relro,-z,now)
  endif()
endif()

find_package(Threads REQUIRED)
include_directories(src)

if(APPLE AND NOT OPENSSL_ROOT_DIR AND NOT DEFINED ENV{OPENSSL_ROOT_DIR})
  find_program(BREW_PROGRAM brew)
  if(BREW_PROGRAM)
    execute_process(COMMAND ${BREW_PROGRAM} --prefix openssl@3
                    OUTPUT_VARIABLE openssl_prefix OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(openssl_prefix AND EXISTS "${openssl_prefix}/include/openssl/ssl.h")
      set(OPENSSL_ROOT_DIR ${openssl_prefix})
    endif()
  endif()
endif()
find_package(OpenSSL 3 REQUIRED)

# --- The layers under the application (headless) -----------------------------

add_library(rev_base STATIC
  src/base/arena.c src/base/array.c src/base/str.c src/base/map.c
  src/base/utf8.c src/base/grapheme.c src/base/pool.c
  src/base/regex.c src/base/fuzzy.c src/base/json.c src/base/sha256.c src/base/secret.c
  src/base/keys.c src/base/md5.c src/base/base64.c src/base/png.c src/base/svg.c)
target_link_libraries(rev_base PUBLIC Threads::Threads m)

add_library(rev_os STATIC src/platform/os.c src/platform/watch.c src/platform/channel.c
  src/platform/process.c src/platform/socket.c src/platform/tls.c
  src/platform/crash.c src/platform/command.c)
target_link_libraries(rev_os PUBLIC rev_base)
target_link_libraries(rev_os PRIVATE OpenSSL::SSL OpenSSL::Crypto)
if(APPLE)
  target_link_libraries(rev_os PUBLIC "-framework CoreServices")
endif()

add_library(rev_telemetry STATIC src/telemetry/telemetry.c src/telemetry/diagnostics.c
  src/telemetry/cpu.c src/telemetry/memory.c)
target_link_libraries(rev_telemetry PUBLIC rev_os)

add_library(rev_core STATIC
  src/text/diff.c src/text/markdown.c
  src/workspace/git.c src/workspace/review.c
  src/net/http.c src/net/spawn.c src/net/hosting_github.c)
target_link_libraries(rev_core PUBLIC rev_os)

# --- Window and renderer -------------------------------------------------------

if(REV_APP)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)

if(REV_RENDERER STREQUAL "AUTO")
  if(APPLE)
    set(REV_USE_METAL ON)
  else()
    set(REV_USE_METAL OFF)
  endif()
elseif(REV_RENDERER STREQUAL "METAL")
  set(REV_USE_METAL ON)
else()
  set(REV_USE_METAL OFF)
endif()
endif()

# Model providers, the agent loop, external agents (Agent Client Protocol) and the tools of
# Rev's own agent. Headless: over core only.
add_library(rev_ai STATIC src/ai/provider.c src/ai/tools.c src/ai/mcp.c src/ai/agent.c
  src/ai/acp.c src/ai/rules.c src/ai/install.c)
target_link_libraries(rev_ai PUBLIC rev_core)

if(REV_APP)
add_library(rev_window STATIC src/platform/window_sdl.c)
target_link_libraries(rev_window PUBLIC rev_os PkgConfig::SDL3)
if(APPLE)
  enable_language(OBJC)
  target_sources(rev_window PRIVATE src/platform/cocoa.m)
  set_source_files_properties(src/platform/cocoa.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(rev_window PUBLIC "-framework Cocoa" "-framework ImageIO"
                        "-framework QuartzCore" "-framework UserNotifications")
endif()

add_library(rev_gfx STATIC src/gfx/batch.c src/gfx/font.c)
target_link_libraries(rev_gfx PUBLIC rev_base PkgConfig::FREETYPE PkgConfig::HARFBUZZ)
if(REV_USE_METAL)
  enable_language(OBJC)
  target_sources(rev_gfx PRIVATE src/gfx/renderer_metal.m)
  set_source_files_properties(src/gfx/renderer_metal.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(rev_gfx PUBLIC "-framework Metal" "-framework QuartzCore"
                        "-framework Foundation" "-framework CoreGraphics")
  target_compile_definitions(rev_window PRIVATE REV_METAL)
else()
  find_package(OpenGL REQUIRED)
  target_sources(rev_gfx PRIVATE src/gfx/renderer.c)
  target_link_libraries(rev_gfx PUBLIC OpenGL::GL)
  target_compile_definitions(rev_gfx PUBLIC GL_SILENCE_DEPRECATION)
endif()

# --- Icons, embedded -----------------------------------------------------------

include(cmake/embed.cmake)
file(GLOB icon_files CONFIGURE_DEPENDS icons/*.svg)
set(icon_args)
set(icon_list "// Generated by CMakeLists.txt. Do not edit.\n#define REV_ICONS(X)")
foreach(file ${icon_files})
  get_filename_component(name ${file} NAME_WE)
  list(APPEND icon_args k_icon_${name} ${file})
  string(APPEND icon_list " \\\n    X(${name})")
endforeach()
file(WRITE ${CMAKE_BINARY_DIR}/icon_list.h.tmp "${icon_list}\n")
configure_file(${CMAKE_BINARY_DIR}/icon_list.h.tmp ${CMAKE_BINARY_DIR}/icon_list.h COPYONLY)
embed_text(${CMAKE_BINARY_DIR}/embedded_icons.c ${icon_args})

# --- The application -------------------------------------------------------------

# Everything but main is compiled once, as objects that both the program and its tests link.
file(GLOB app_sources CONFIGURE_DEPENDS src/app/*.c)
list(FILTER app_sources EXCLUDE REGEX "/entry\\.c$")
add_library(rev_app OBJECT ${app_sources} ${CMAKE_BINARY_DIR}/embedded_icons.c)
target_include_directories(rev_app PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(rev_app PUBLIC rev_core rev_ai rev_telemetry rev_window rev_gfx)
add_executable(rev src/app/entry.c)
# The commit the program is built from, for the About panel: looked up at every build.
if(CMAKE_BUILD_TYPE MATCHES "^Rel" AND NOT REV_SANITIZE)
  set(channel "release")
else()
  set(channel "debug")
endif()
add_custom_target(rev_version
  COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -DCHANNEL=${channel}
          -DOUTPUT=${CMAKE_BINARY_DIR}/generated/version.h
          -P ${CMAKE_SOURCE_DIR}/cmake/version.cmake
  BYPRODUCTS ${CMAKE_BINARY_DIR}/generated/version.h
  COMMENT "Looking up the commit" VERBATIM)
add_dependencies(rev_app rev_version)
target_link_libraries(rev PRIVATE rev_app)
if(APPLE)
  # The program started outside Rev.app (make run, rev review) has no Info.plist beside it, and
  # the menu bar would show the file's name, "rev". This one, inside the program, names it. It
  # has no identifier on purpose: only the bundle may ask for notifications.
  set(embedded_plist ${CMAKE_SOURCE_DIR}/packaging/macos/embedded.plist)
  target_link_options(rev PRIVATE
    "LINKER:-sectcreate,__TEXT,__info_plist,${embedded_plist}")
  set_property(TARGET rev APPEND PROPERTY LINK_DEPENDS ${embedded_plist})
endif()
endif() # REV_APP

# --- Tests ------------------------------------------------------------------------

# A stand-in for GitHub's API in C, which the tests of net/hosting start as a child process.
# (The application's scripted tests use tests/fake_github.py instead.)
add_executable(fake_github tests/fake_github.c)
target_link_libraries(fake_github PRIVATE rev_base)
# A scripted model (Anthropic's Messages API and chat completions) and a small external
# agent (Agent Client Protocol), for the tests of the agent.
add_executable(fake_model tests/fake_model.c)
target_link_libraries(fake_model PRIVATE rev_base)
add_executable(fake_acp tests/fake_acp.c)
target_link_libraries(fake_acp PRIVATE rev_base)
# A small MCP server, with a tool that may be called and one that must not.
add_executable(fake_mcp tests/fake_mcp.c)
target_link_libraries(fake_mcp PRIVATE rev_base)

# Unit tests and property tests of the layers and of the application's own logic. No window is
# opened: they run without a display.
file(GLOB test_sources CONFIGURE_DEPENDS tests/test_*.c)
if(NOT REV_APP)
  # Without the application: the tests of the layers alone.
  list(FILTER test_sources EXCLUDE REGEX "/test_app\\.c$")
endif()
add_executable(rev_tests ${test_sources} tests/prop.c)
target_include_directories(rev_tests PRIVATE tests)
target_compile_definitions(rev_tests PRIVATE
  REV_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data"
  REV_FAKE_GITHUB="$<TARGET_FILE:fake_github>"
  REV_FAKE_MODEL="$<TARGET_FILE:fake_model>"
  REV_FAKE_ACP="$<TARGET_FILE:fake_acp>"
  REV_FAKE_MCP="$<TARGET_FILE:fake_mcp>"
  REV_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_dependencies(rev_tests fake_github fake_model fake_acp fake_mcp)
if(REV_APP)
  target_link_libraries(rev_tests PRIVATE rev_app)
else()
  target_link_libraries(rev_tests PRIVATE rev_ai rev_telemetry)
endif()
enable_testing()
add_test(NAME unit COMMAND rev_tests)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME mutate_selftest
           COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/mutate.py --self-test)
endif()
