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
