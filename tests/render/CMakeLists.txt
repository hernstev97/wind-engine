# GPU launches are explicit and serialized. Default ctest remains safe on CPU workers.
add_custom_target(gpu-check
  COMMAND "${Python3_EXECUTABLE}" -B scripts/verify_gpu.py --bin "$<TARGET_FILE_DIR:rendercheck>"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  DEPENDS rendercheck wind_editor worldctl
  USES_TERMINAL VERBATIM)

add_custom_target(shimmer_gate
  COMMAND "${Python3_EXECUTABLE}" -B scripts/wind_eyes.py examples/robot/scene.json
    --grass --character robot --validate --shimmer-gate --bin "$<TARGET_FILE_DIR:rendercheck>"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  DEPENDS rendercheck
  USES_TERMINAL VERBATIM)

add_custom_target(terrain-check
  COMMAND "${Python3_EXECUTABLE}" -B scripts/verify_terrain.py --bin "$<TARGET_FILE_DIR:rendercheck>"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  DEPENDS rendercheck wind_editor worldctl
  USES_TERMINAL VERBATIM)

add_executable(editor_asset_tests asset_probe.cpp)
wind_target(editor_asset_tests)
target_link_libraries(editor_asset_tests PRIVATE wind_live_assets)
target_include_directories(editor_asset_tests PRIVATE "${PROJECT_SOURCE_DIR}/engine/platform_pc/include")
add_test(NAME editor.assets COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/assets.py"
  "$<TARGET_FILE:editor_asset_tests>")
add_test(NAME editor.cpu_links COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_cpu.py"
  "$<TARGET_FILE:editor_asset_tests>")

# Same headless command as rendercheck. Only the probe executable wraps
# allocations from the linked application and its static archives.
add_executable(water_allocations water_allocations.cpp ../../tools/rendercheck/basin.cpp)
wind_target(water_allocations)
target_link_libraries(water_allocations PRIVATE wind_capture sim_core)
add_executable(rendercheck_allocations grass_allocations.cpp ../../tools/rendercheck/rapids.cpp)
wind_target(rendercheck_allocations)
target_link_libraries(rendercheck_allocations PRIVATE wind_capture wind_json)
target_include_directories(rendercheck_allocations PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT WIND_SANITIZER)
  add_executable(wind_editor_allocations)
  wind_target(wind_editor_allocations)
  get_target_property(editor_sources wind_editor SOURCES)
  list(TRANSFORM editor_sources PREPEND "${PROJECT_SOURCE_DIR}/apps/wind_editor/")
  target_sources(wind_editor_allocations PRIVATE ${editor_sources})
  target_include_directories(wind_editor_allocations PRIVATE ../placement "${PROJECT_SOURCE_DIR}/engine/render_vk/src")
  target_compile_definitions(wind_editor_allocations PRIVATE WIND_EDITOR_HEAP_PROBE)
  target_link_libraries(wind_editor_allocations PRIVATE wind_capture wind_volk wind_imgui nlohmann_json::nlohmann_json)
endif()
if(NOT WIND_SANITIZER STREQUAL "address,undefined")
  foreach(symbol malloc calloc realloc aligned_alloc posix_memalign _Znwm _Znam _ZnwmSt11align_val_t _ZnamSt11align_val_t)
    if(TARGET wind_editor_allocations)
      target_link_options(wind_editor_allocations PRIVATE "LINKER:--wrap=${symbol}")
    endif()
    target_link_options(water_allocations PRIVATE "LINKER:--wrap=${symbol}")
    target_link_options(rendercheck_allocations PRIVATE "LINKER:--wrap=${symbol}")
  endforeach()
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT WIND_SANITIZER)
  add_custom_target(grass-check
    COMMAND "${Python3_EXECUTABLE}" -B scripts/verify_grass.py --bin "$<TARGET_FILE_DIR:rendercheck>"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    DEPENDS rendercheck rendercheck_allocations wind_editor worldctl ball_tests grass_field_tests
    USES_TERMINAL VERBATIM)
endif()

add_executable(robot_import robot_import.cpp)
wind_target(robot_import)
target_link_libraries(robot_import PRIVATE wind_live_assets wind_assets wind_json)
add_test(NAME editor.robot_import COMMAND robot_import
  "${PROJECT_SOURCE_DIR}/assets/characters/default-robot" "${PROJECT_SOURCE_DIR}/docs/agents/default-robot-spec.json")
add_test(NAME editor.robot_cpu_links COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_cpu.py"
  "$<TARGET_FILE:robot_import>")

if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT WIND_SANITIZER)
  add_custom_target(robot-check
    COMMAND "${Python3_EXECUTABLE}" -B scripts/verify_robot.py
      --bin "$<PATH:RELATIVE_PATH,$<TARGET_FILE_DIR:rendercheck>,${PROJECT_SOURCE_DIR}>"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    DEPENDS rendercheck rendercheck_allocations wind_editor worldctl ball_tests robot_import robot_tests
    USES_TERMINAL VERBATIM)
endif()
