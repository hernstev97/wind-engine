cmake_minimum_required(VERSION 3.25)
project(WindEngine VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "Use the Linux Clang presets for this phase")
endif()
find_program(WIND_MOLD mold REQUIRED)
find_program(WIND_SCCACHE sccache REQUIRED)
find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)
include(CTest)

option(WIND_GRAPHICS "Build Vulkan renderer, editor and capture tools" ON)
set(WIND_SANITIZER "" CACHE STRING "Sanitizer instrumentation")
set_property(CACHE WIND_SANITIZER PROPERTY STRINGS "" "address,undefined" "thread")
set(WIND_DEPS_DIR "${PROJECT_SOURCE_DIR}/.cache/deps")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
add_link_options(-fuse-ld=mold)
# Stabilize __FILE__, source_location and debug paths across checkout locations.
add_compile_options("-ffile-prefix-map=${PROJECT_SOURCE_DIR}=.")

if(WIND_SANITIZER)
  if(NOT WIND_SANITIZER MATCHES "^(address,undefined|thread)$")
    message(FATAL_ERROR "Unsupported WIND_SANITIZER")
  endif()
  add_compile_options("-fsanitize=${WIND_SANITIZER}" -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options("-fsanitize=${WIND_SANITIZER}")
endif()

function(wind_target target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror -Wconversion
                         -Wsign-conversion -Wshadow -Wnon-virtual-dtor)
  if(NOT wind_graphics_scope)
    target_compile_options(${target} PRIVATE -fno-fast-math -ffp-contract=off -fno-associative-math)
    set_property(GLOBAL APPEND PROPERTY WIND_CPU_TARGETS "${target}")
  endif()
endfunction()

if(NOT WIND_GRAPHICS)
  set(deps_selection --cpu-only)
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  deps.lock.json THIRD_PARTY_NOTICES.md scripts/setup_deps.py)
execute_process(
  COMMAND "${Python3_EXECUTABLE}" scripts/setup_deps.py --check-ready ${deps_selection}
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  COMMAND_ERROR_IS_FATAL ANY)

add_library(wind_json INTERFACE)
target_include_directories(wind_json SYSTEM INTERFACE "${WIND_DEPS_DIR}/json/single_include")
add_library(nlohmann_json::nlohmann_json ALIAS wind_json)

# New engine modules join the CPU graph by default. Keep the full-build
# directories in dependency order and never configure them on CPU workers.
set(wind_full_dirs engine/assets tools/wind_import engine/platform_pc engine/render_vk
                   tools/capture tools/rendercheck apps/wind_editor)
set(wind_graphics_scope OFF)
file(GLOB wind_modules RELATIVE "${PROJECT_SOURCE_DIR}" CONFIGURE_DEPENDS "engine/*/CMakeLists.txt")
foreach(module IN LISTS wind_modules)
  cmake_path(GET module PARENT_PATH dir)
  if(NOT dir IN_LIST wind_full_dirs)
    add_subdirectory("${dir}")
  endif()
endforeach()
add_subdirectory(tools/worldctl)
if(BUILD_TESTING)
  add_subdirectory(tests/world)
  add_subdirectory(tests/nature)
  add_executable(play_mouse_tests tests/editor/play_mouse.cpp)
  wind_target(play_mouse_tests)
  target_compile_definitions(play_mouse_tests PRIVATE WIND_EDITOR_INPUT_ONLY)
  target_include_directories(play_mouse_tests PRIVATE apps/wind_editor tools/capture
                             engine/render_vk/include engine/platform_pc/include)
  target_link_libraries(play_mouse_tests PRIVATE world_core)
  add_test(NAME editor.play_mouse COMMAND play_mouse_tests)
endif()

if(WIND_GRAPHICS)
  set(wind_graphics_scope ON)
  include(cmake/Graphics.cmake)
  foreach(dir IN LISTS wind_full_dirs)
    add_subdirectory("${dir}")
  endforeach()
  if(BUILD_TESTING)
    add_subdirectory(tests/render)
  endif()
  unset(wind_graphics_scope)
endif()

include(cmake/Checks.cmake)
