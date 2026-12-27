find_program(WIND_CLANG_FORMAT clang-format REQUIRED)
find_program(WIND_CLANG_TIDY clang-tidy REQUIRED)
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
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_cpu.py"
            "$<TARGET_FILE:world_core>" "$<TARGET_FILE:sim_core>" "$<TARGET_FILE:worldctl>"
            "$<TARGET_FILE:world_tests>" "$<TARGET_FILE:sim_tests>" "$<TARGET_FILE:Jolt>"
            "$<TARGET_FILE:nature_sim>" "$<TARGET_FILE:nature_tests>" "$<TARGET_FILE:nature_bench>")
endif()
