add_library(world_core STATIC
  src/codec.cpp
  src/io.cpp
  src/shore.cpp
  src/terrain.cpp
  src/world.cpp
)
wind_target(world_core)
target_include_directories(world_core PUBLIC include)
target_link_libraries(world_core PRIVATE nlohmann_json::nlohmann_json)
target_include_directories(world_core PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
