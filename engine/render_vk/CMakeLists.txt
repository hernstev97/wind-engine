wind_shader(shaders/scene.slang vertex vertexMain)
wind_shader(shaders/scene.slang vertex shadowMain)
wind_shader(shaders/scene.slang fragment pixelMain)
wind_shader(shaders/scene.slang compute cullMain)
get_property(shaders DIRECTORY PROPERTY WIND_SHADER_HEADERS)
add_custom_target(wind_shaders DEPENDS ${shaders})

add_library(render_vk STATIC
  src/budget.cpp src/device.cpp src/geometry.cpp src/pipelines.cpp
  src/presenter.cpp src/renderer.cpp src/resources.cpp src/scene_pass.cpp)
wind_target(render_vk)
add_dependencies(render_vk wind_shaders)
target_include_directories(render_vk PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(render_vk PUBLIC world_core platform_pc PRIVATE wind_vma)
target_include_directories(render_vk PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
