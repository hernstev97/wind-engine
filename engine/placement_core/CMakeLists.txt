add_library(placement_core STATIC src/path_spline.cpp src/path_strip.cpp src/prop_placer.cpp
                                  src/bridge_assembly.cpp src/layout.cpp src/meadow_packer.cpp
                                  src/meadow_ring.cpp src/wind_shelter.cpp src/grass_field.cpp)
wind_target(placement_core)
target_compile_options(placement_core PRIVATE -fno-fast-math -ffp-contract=off -fno-associative-math)
target_include_directories(placement_core PUBLIC include)
target_link_libraries(placement_core PUBLIC world_core nature_sim)

if(BUILD_TESTING)
  add_subdirectory(../../tests/placement "${PROJECT_BINARY_DIR}/tests/placement")
endif()
