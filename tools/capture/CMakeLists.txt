add_library(wind_capture STATIC application.cpp river.cpp script.cpp script_input.cpp video.cpp benchmark.cpp document.cpp window.cpp repro.cpp output.cpp reload.cpp playback.cpp robot.cpp)
wind_target(wind_capture)
target_include_directories(wind_capture PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wind_capture PUBLIC render_vk placement_core PRIVATE sim_core wind_assets wind_png nlohmann_json::nlohmann_json)
target_include_directories(wind_capture PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")

# Import workers own no Vulkan objects. Test the loader without device access.
add_library(wind_live_assets STATIC asset.cpp robot_asset.cpp)
wind_target(wind_live_assets)
target_include_directories(wind_live_assets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/engine/render_vk/include"
  PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
target_link_libraries(wind_live_assets PUBLIC world_core sim_core PRIVATE wind_assets wind_png wind_json fastgltf::fastgltf)
target_link_libraries(wind_capture PRIVATE wind_live_assets)
set(robot_manifest "${PROJECT_SOURCE_DIR}/assets/characters/default-robot/unit-07.manifest.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${robot_manifest}")
file(SHA256 "${robot_manifest}" robot_pin)
target_compile_definitions(wind_live_assets PRIVATE WIND_ROBOT_MANIFEST="${robot_pin}")
