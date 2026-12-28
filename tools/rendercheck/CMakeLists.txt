add_executable(rendercheck main.cpp gi_wall.cpp basin.cpp overwash.cpp wading.cpp rapids.cpp)
wind_target(rendercheck)
target_link_libraries(rendercheck PRIVATE wind_capture wind_json sim_core wind_live_assets)
target_include_directories(rendercheck PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
