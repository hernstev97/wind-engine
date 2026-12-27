# GPU launches are explicit and serialized. Default ctest remains safe on CPU workers.
add_custom_target(gpu-check
  COMMAND "${Python3_EXECUTABLE}" -B scripts/verify_gpu.py --bin "$<TARGET_FILE_DIR:rendercheck>"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  DEPENDS rendercheck wind_editor worldctl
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
