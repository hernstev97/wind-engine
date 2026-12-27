add_executable(worldctl main.cpp)
wind_target(worldctl)
target_link_libraries(worldctl PRIVATE world_core nlohmann_json::nlohmann_json)
target_include_directories(worldctl PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
