find_package(Threads REQUIRED)
add_executable(world_tests world_tests.cpp)
wind_target(world_tests)
target_link_libraries(world_tests PRIVATE world_core Threads::Threads)
add_test(NAME world.transactions COMMAND world_tests)
add_test(NAME world.terrain_scene COMMAND world_tests
  "${PROJECT_SOURCE_DIR}/examples/terrain/hill_and_lake.json"
  "${PROJECT_SOURCE_DIR}/examples/terrain/raise_island.json")
add_test(NAME world.cli
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli.py"
          "$<TARGET_FILE:worldctl>" "${PROJECT_SOURCE_DIR}/examples/world"
          "${CMAKE_CURRENT_BINARY_DIR}")
