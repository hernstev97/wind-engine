add_library(platform_pc STATIC src/gpu_lock.cpp src/channel.cpp src/watcher.cpp)
wind_target(platform_pc)
target_include_directories(platform_pc PUBLIC include)
