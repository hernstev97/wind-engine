add_executable(wind_editor main.cpp controls.cpp input.cpp layout.cpp viewport.cpp construct.cpp software.cpp)
wind_target(wind_editor)
target_include_directories(wind_editor PRIVATE "${PROJECT_SOURCE_DIR}/engine/render_vk/src")
target_link_libraries(wind_editor PRIVATE wind_capture wind_volk wind_imgui nlohmann_json::nlohmann_json)
