add_executable(rendercheck main.cpp basin.cpp overwash.cpp)
wind_target(rendercheck)
target_link_libraries(rendercheck PRIVATE wind_capture wind_json)
target_include_directories(rendercheck PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
