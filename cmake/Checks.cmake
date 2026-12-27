find_program(WIND_CLANG_FORMAT clang-format REQUIRED)
find_program(WIND_CLANG_TIDY clang-tidy REQUIRED)

# Resolve sources after target_sources() and nested test directories have run.
# sim_tests, for example, is defined outside its source directory.
get_property(cpu_targets GLOBAL PROPERTY WIND_CPU_TARGETS)
set(cpu_binaries "$<TARGET_FILE:Jolt>")
set(cpu_modules)
foreach(target IN LISTS cpu_targets)
  get_target_property(base "${target}" SOURCE_DIR)
  get_target_property(sources "${target}" SOURCES)
  set(paths)
  foreach(source IN LISTS sources)
    # Resolve conditional sources at generation time, before normalizing
    # absolute or target-relative paths. JOIN drops inactive entries.
    set(absolute "$<PATH:ABSOLUTE_PATH,NORMALIZE,${source},${base}>")
    list(APPEND paths "$<$<BOOL:${source}>:$<PATH:RELATIVE_PATH,${absolute},${PROJECT_SOURCE_DIR}>>")
  endforeach()
  list(JOIN paths "$<SEMICOLON>" paths)
  set(paths_json "\"$<JOIN:${paths},\"$<COMMA> \">\"")
  set(binary "$<TARGET_FILE:${target}>")
  list(APPEND cpu_binaries "${binary}")
  list(APPEND cpu_modules
    "    {\"name\":\"${target}\",\"binary\":\"$<PATH:RELATIVE_PATH,${binary},${PROJECT_BINARY_DIR}>\",\"sources\":[${paths_json}]}")
endforeach()
list(JOIN cpu_modules ",\n" modules_json)
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/wind_modules.json"
  CONTENT "{\"schema\":1,\"targets\":[\n${modules_json}\n]}\n")

file(GLOB_RECURSE wind_sources CONFIGURE_DEPENDS
  "apps/*.cpp" "apps/*.hpp" "engine/*.cpp" "engine/*.hpp"
  "tools/*.cpp" "tools/*.hpp" "tests/*.cpp" "tests/*.hpp")
add_custom_target(format-check
  COMMAND "${WIND_CLANG_FORMAT}" --style=file --dry-run --Werror ${wind_sources}
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" VERBATIM)
add_custom_target(tidy
  COMMAND "${Python3_EXECUTABLE}" scripts/tidy.py "${WIND_CLANG_TIDY}" "${PROJECT_BINARY_DIR}"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" USES_TERMINAL VERBATIM)
if(WIND_GRAPHICS)
  add_dependencies(tidy wind_shaders)
endif()

if(BUILD_TESTING)
  add_test(NAME contracts.dependencies
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/test_setup_deps.py" ${deps_selection})
  add_test(NAME contracts.toolchain
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_build.py"
            "${PROJECT_BINARY_DIR}" "${WIND_GRAPHICS}" "${WIND_SANITIZER}")
  add_test(NAME contracts.build_tools
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/tools/test_build_tools.py" -v)
  add_test(NAME contracts.headers
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_headers.py"
            "${CMAKE_CXX_COMPILER}")
  add_test(NAME contracts.terrain_boundary
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_terrain_boundary.py"
            "${CMAKE_CXX_COMPILER}" "${PROJECT_BINARY_DIR}")
  add_test(NAME contracts.physics_option
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/test_physics_option.py"
            "${PROJECT_BINARY_DIR}")
  add_test(NAME contracts.cpu_links
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_cpu.py" ${cpu_binaries})
endif()
