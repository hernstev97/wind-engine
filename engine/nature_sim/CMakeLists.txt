add_library(nature_sim STATIC src/wind_field.cpp src/meadow.cpp src/track_history.cpp src/surface_loads.cpp src/bridge.cpp src/shallow_water.cpp src/overwash.cpp src/lake_wave_field.cpp)
wind_target(nature_sim)
target_include_directories(nature_sim PUBLIC include)
