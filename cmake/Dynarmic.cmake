# SPDX-License-Identifier: GPL-3.0-or-later
# Mirror x86Sim linux/arm64jit/CMakeLists.txt. Build just the ARM64 frontend.
set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
set(DYNARMIC_FRONTENDS A64 CACHE STRING "" FORCE)
set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(src "${PROJECT_SOURCE_DIR}/external/dynarmic")
if(NOT EXISTS "${src}/externals/mcl/CMakeLists.txt")
  message(FATAL_ERROR "Initialize Dynarmic and its externals as shown in README.md")
endif()
find_package(Git REQUIRED)
# Keep patch paths out of the bundled projects' source lists.
function(win64sim_prepare_backend src port)
  set(patches "${PROJECT_SOURCE_DIR}/patches/dynarmic-counted.patch"
              "${PROJECT_SOURCE_DIR}/patches/dynarmic-monitor.patch")
  if(WIN32)
    list(APPEND patches "${PROJECT_SOURCE_DIR}/patches/dynarmic-win64.patch")
  endif()
  # Patch the build copy only. Refresh touched inputs even on low-resolution
  # filesystems where CMake's timestamp check could miss a prior application.
  file(COPY "${src}/" DESTINATION "${port}" PATTERN ".git" EXCLUDE)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${patches})
  foreach(patch IN LISTS patches)
    file(STRINGS "${patch}" patch_headers REGEX "^--- a/")
    foreach(header IN LISTS patch_headers)
      string(SUBSTRING "${header}" 6 -1 file)
      configure_file("${src}/${file}" "${port}/${file}" COPYONLY)
    endforeach()
  endforeach()
  execute_process(COMMAND "${GIT_EXECUTABLE}" apply --no-index --whitespace=error ${patches}
                  WORKING_DIRECTORY "${port}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

set(port "${PROJECT_BINARY_DIR}/dynarmic-src")
win64sim_prepare_backend("${src}" "${port}")
add_subdirectory("${port}" dynarmic EXCLUDE_FROM_ALL)
if(WIN32)
  target_compile_definitions(dynarmic PRIVATE NOMINMAX)
  target_include_directories(dynarmic PRIVATE "${PROJECT_SOURCE_DIR}/windows/dynarmic")
endif()
