cmake_minimum_required(VERSION 3.19)

project(xplat-launcher)

enable_language(ASM)

set(CMAKE_SHARED_LINKER_FLAGS_RELEASE "${CMAKE_SHARED_LINKER_FLAGS_CMAKE_SHARED_LINKER_FLAGS_RELEASE} -s")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} -s")

set(CMAKE_PLATFORM_NO_VERSIONED_SONAME TRUE)
if(LINUX AND NOT ANDROID)
  set(CMAKE_SKIP_BUILD_RPATH FALSE)
  set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
  set(CMAKE_INSTALL_RPATH "$ORIGIN")
  set(CMAKE_INSTALL_RPATH_USE_LINK_PATH FALSE)
endif()

if(COMMAND cmake_policy)
    cmake_policy(SET CMP0003 NEW)
endif()

set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(BUILD_TESTING OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# AddressSanitizer for Linux test/debug builds. The runtime bridge is dlopen'ed
# by tjsrun, so every dependency is instrumented as well: address sanitizer only
# sees code compiled into the library.
set(_pxseedloader_asan_default OFF)
if(LINUX AND NOT ANDROID)
  if(CMAKE_BUILD_TYPE MATCHES "^(Debug|RelWithDebInfo)$")
    set(_pxseedloader_asan_default ON)
  endif()
  if(DEFINED ENV{PXSEEDLOADER_SANITIZE_ADDRESS} AND
     "$ENV{PXSEEDLOADER_SANITIZE_ADDRESS}" MATCHES "^(1|ON|TRUE|YES|on|true|yes)$")
    set(_pxseedloader_asan_default ON)
  endif()
endif()
option(PXSEEDLOADER_SANITIZE_ADDRESS "Build with AddressSanitizer (desktop Linux only)" ${_pxseedloader_asan_default})
if(PXSEEDLOADER_SANITIZE_ADDRESS)
  if(NOT (LINUX AND NOT ANDROID))
    message(FATAL_ERROR "PXSEEDLOADER_SANITIZE_ADDRESS is only supported on desktop Linux")
  endif()
  message(STATUS "AddressSanitizer enabled for this build")
  add_compile_options(-fsanitize=address -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address)
  set(PXSEEDLOADER_SANITIZE_ADDRESS_APPLIED TRUE)
endif()


#Seemed shared object on linux require this options to build shared object.
if(CMAKE_SYSTEM_NAME STREQUAL Linux)
set(CMAKE_POSITION_INDEPENDENT_CODE TRUE)
endif()

if(XPLATJ_GUESS_TOOLCHAIN_VARIABLE)
include(guess_by_compiler.toolchain.cmake)
endif()


if("${DEPS_SOURCE_DIRS}" STREQUAL "")
  if(NOT ("$ENV{DEPS_SOURCE_DIRS}" STREQUAL ""))
    set(DEPS_SOURCE_DIRS $ENV{DEPS_SOURCE_DIRS})
  else()
    get_filename_component(DEPS_SOURCE_DIRS ../deps ABSOLUTE)
  endif()
endif()


if(NOT TARGET uv_a)
add_subdirectory("${DEPS_SOURCE_DIRS}/libuv" ./build-libuv EXCLUDE_FROM_ALL)
endif()

set(PXPRPC_RTBRIDGE_BUILD_EXE OFF)

add_executable(launcher launcher.c)

# Test runner: run a JS file in the tjs runtime, see tests/tjsrun.c.
add_executable(tjsrun tests/tjsrun.c)


if(LINUX AND NOT ANDROID)
  target_link_libraries(launcher dl)
  target_link_libraries(tjsrun dl)
endif()

# Keep the JS unit tests next to the runner, so "tjsrun js/run-all.js" works
# from the build dir.
add_custom_target(tjsrun_js ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_LIST_DIR}/tests/js" "$<TARGET_FILE_DIR:tjsrun>/js")
add_dependencies(tjsrun tjsrun_js)

add_subdirectory(${DEPS_SOURCE_DIRS}/SDL ./build-sdl EXCLUDE_FROM_ALL)
add_subdirectory(${DEPS_SOURCE_DIRS}/widcc-jit ./build-widcc-jit EXCLUDE_FROM_ALL)
add_subdirectory(${DEPS_SOURCE_DIRS}/txiki.js ./build-txiki.js EXCLUDE_FROM_ALL)
add_subdirectory(${DEPS_SOURCE_DIRS}/simpleffi ./build-simpleffi.js EXCLUDE_FROM_ALL)

list(APPEND PXPRPC_RTBIRDGE_MODULES_DIRS ${CMAKE_CURRENT_LIST_DIR}/../pxprpc-modules)
add_subdirectory(${DEPS_SOURCE_DIRS}/PxpRpc/runtime_bridge ./build-pxprpc_rtbridge)




