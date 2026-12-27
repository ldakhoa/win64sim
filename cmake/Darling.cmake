# SPDX-License-Identifier: GPL-3.0-or-later
# Build only the portable RPC and shared-queue parts of x86Sim's server.
find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
set(dserver "${PROJECT_SOURCE_DIR}/external/darlingserver")
set(rpcgen "${dserver}/scripts/generate-rpc-wrappers.py")
if(NOT EXISTS "${rpcgen}")
  message(FATAL_ERROR "Initialize the external/darlingserver submodule")
endif()
set(rpcdir "${PROJECT_BINARY_DIR}/generated/darlingserver")
add_custom_command(
  OUTPUT "${rpcdir}/rpc.h" "${rpcdir}/rpc.internal.h" "${rpcdir}/client.c"
  COMMAND "${Python3_EXECUTABLE}" "${rpcgen}" "${rpcdir}/rpc.h"
          "${rpcdir}/rpc.internal.h" "${rpcdir}/client.c" "<darlingserver/rpc.h>"
  DEPENDS "${rpcgen}" VERBATIM)
add_custom_target(darling_rpc DEPENDS "${rpcdir}/rpc.h" "${rpcdir}/rpc.internal.h" "${rpcdir}/client.c")

add_library(darling_transport STATIC host/darling/transport.cpp host/darling/memory_native.cpp)
add_dependencies(darling_transport darling_rpc)
target_include_directories(darling_transport PUBLIC host)
target_include_directories(darling_transport SYSTEM PUBLIC
    "${PROJECT_BINARY_DIR}/generated" "${dserver}/include")
target_compile_options(darling_transport PRIVATE -Wall -Wextra)

add_library(native_platform STATIC host/launcher/native.cpp)
target_compile_options(native_platform PRIVATE -Wall -Wextra)
add_library(darling_client STATIC host/darling/hooks.c host/darling/client.cpp)
target_link_libraries(darling_client PUBLIC darling_transport native_platform)
add_dependencies(darling_client darling_rpc)
set_source_files_properties(host/darling/hooks.c PROPERTIES COMPILE_OPTIONS "-ffunction-sections")

add_library(darling_ipc STATIC "${dserver}/sq/mach-sq.c" host/darling/ports.cpp
    host/darling/session.cpp host/darling/memory.cpp host/darling/mig.cpp
    host/darling/notifications.cpp host/darling/simhost.cpp)
target_link_libraries(darling_ipc PUBLIC darling_transport)
add_dependencies(darling_ipc darling_rpc)
target_compile_options(darling_ipc PRIVATE -Wall -Wextra)

if(WIN32)
  set(process_source host/darling/process_windows.cpp)
else()
  set(process_source host/darling/process_posix.cpp)
endif()
add_executable(win64sim-server host/darling/server.cpp "${process_source}")
add_dependencies(win64sim-server darling_rpc)
target_link_libraries(win64sim-server PRIVATE darling_ipc)
target_compile_options(win64sim-server PRIVATE -Wall -Wextra)
find_package(Threads REQUIRED)
add_executable(win64sim host/launcher/lease.cpp host/launcher/main.cpp
    host/simfb/ring.cpp host/simfb/png.cpp host/simfb/view.cpp
    host/launcher/device.cpp host/launcher/registry.cpp "${process_source}")
add_dependencies(win64sim darling_rpc)
target_link_libraries(win64sim PRIVATE darling_ipc native_platform Threads::Threads)
if(WIN32)
  target_link_libraries(win64sim PRIVATE user32 gdi32)
endif()
target_compile_options(win64sim PRIVATE -Wall -Wextra)
enable_testing()
foreach(test IN ITEMS ports session complex domain)
  add_executable(${test}-test tests/${test}.cpp)
  add_dependencies(${test}-test darling_rpc)
  target_link_libraries(${test}-test PRIVATE darling_ipc)
  target_compile_options(${test}-test PRIVATE -Wall -Wextra)
  add_test(NAME mach-${test} COMMAND ${test}-test)
  set_tests_properties(mach-${test} PROPERTIES TIMEOUT 20)
endforeach()
