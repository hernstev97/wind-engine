add_library(platform_pc STATIC src/gpu_lock.cpp)
wind_target(platform_pc)
target_include_directories(platform_pc PUBLIC include)
