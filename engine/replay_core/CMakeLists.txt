add_library(replay_core STATIC
  src/camera_sync.cpp
  src/codec.cpp
  src/integrity.cpp
  src/replay_tape.cpp
  src/save_package.cpp)
wind_target(replay_core)
target_compile_options(replay_core PRIVATE -fno-fast-math -ffp-contract=off -fno-associative-math)
target_include_directories(replay_core PUBLIC include)
target_link_libraries(replay_core PUBLIC sim_core PRIVATE wind_json)

if(BUILD_TESTING)
  add_subdirectory("${PROJECT_SOURCE_DIR}/tests/replay" "${PROJECT_BINARY_DIR}/tests/replay")
endif()
