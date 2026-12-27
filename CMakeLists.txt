# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
project(Win64Sim LANGUAGES C CXX)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  message(FATAL_ERROR "Win64Sim requires an x64 host")
endif()
if(WIN32 AND NOT MINGW)
  message(FATAL_ERROR "Build with the native MSYS2 UCRT64 toolchain")
elseif(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "Supported hosts are Windows x64 and Linux x86-64")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(cmake/Dynarmic.cmake)
include(cmake/Darling.cmake)

add_library(macho_images STATIC
    host/arm64jit/macho.cpp
    host/arm64jit/cache.cpp
    host/arm64jit/loader.cpp
    host/arm64jit/dyld_info.cpp
    host/arm64jit/vm.cpp)
target_include_directories(macho_images PUBLIC host/arm64jit)
target_compile_options(macho_images PRIVATE -Wall -Wextra)
set_target_properties(macho_images PROPERTIES CXX_VISIBILITY_PRESET hidden)

add_executable(thread-data-test tests/thread_data.cpp)
target_link_libraries(thread-data-test PRIVATE macho_images)
target_compile_options(thread-data-test PRIVATE -Wall -Wextra)
add_test(NAME darwin-thread-data COMMAND thread-data-test)
set_tests_properties(darwin-thread-data PROPERTIES TIMEOUT 20)

add_executable(runtime-test tests/runtime.cpp)
target_link_libraries(runtime-test PRIVATE macho_images)
target_compile_options(runtime-test PRIVATE -Wall -Wextra)
add_test(NAME darwin-private-memory COMMAND runtime-test)
set_tests_properties(darwin-private-memory PROPERTIES TIMEOUT 20)

set(WIN64SIM_GUESTS "" CACHE PATH "Directory of linked ARM64 test images")
if(WIN64SIM_GUESTS)
  add_executable(images-test tests/images.cpp)
  target_link_libraries(images-test PRIVATE macho_images)
  target_compile_options(images-test PRIVATE -Wall -Wextra)
  add_test(NAME macho-images COMMAND images-test "${WIN64SIM_GUESTS}")
  set_tests_properties(macho-images PROPERTIES TIMEOUT 20)
endif()

add_library(arm64jit SHARED
    host/arm64jit/host.cpp
    host/arm64jit/jit.cpp
    host/arm64jit/kernel.cpp
    host/arm64jit/system.cpp
    host/arm64jit/threads.cpp
    host/arm64jit/handlers.cpp)
target_include_directories(arm64jit PUBLIC host/arm64jit)
target_link_libraries(arm64jit PRIVATE dynarmic macho_images)
target_compile_options(arm64jit PRIVATE -Wall -Wextra -mcx16)
set_target_properties(arm64jit PROPERTIES CXX_VISIBILITY_PRESET hidden)
add_executable(arm64host host/arm64host/arm64host.cpp)
target_compile_options(arm64host PRIVATE -Wall -Wextra)
target_link_libraries(arm64host PRIVATE arm64jit darling_client)
