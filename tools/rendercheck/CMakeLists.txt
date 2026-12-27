add_executable(rendercheck main.cpp)
wind_target(rendercheck)
target_link_libraries(rendercheck PRIVATE wind_capture)
