# The loader is resolved at runtime by volk. No SDK discovery in the CPU graph.
add_library(wind_volk STATIC "${WIND_DEPS_DIR}/volk/volk.c")
target_include_directories(wind_volk SYSTEM PUBLIC
  "${WIND_DEPS_DIR}/volk" "${WIND_DEPS_DIR}/vulkan-headers/include")
target_link_libraries(wind_volk PUBLIC ${CMAKE_DL_LIBS})
target_compile_definitions(wind_volk PUBLIC VK_NO_PROTOTYPES)

# Compile the single-header vendor implementation in its own translation unit.
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/vma.cpp" CONTENT
  "#define VMA_IMPLEMENTATION\n#include <vk_mem_alloc.h>\n")
add_library(wind_vma STATIC "${PROJECT_BINARY_DIR}/vma.cpp")
target_include_directories(wind_vma SYSTEM PUBLIC "${WIND_DEPS_DIR}/vma/include")
target_compile_definitions(wind_vma PUBLIC VMA_VULKAN_VERSION=1003000
  VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=1)
target_link_libraries(wind_vma PUBLIC wind_volk)

add_library(wind_png STATIC "${WIND_DEPS_DIR}/lodepng/lodepng.cpp")
target_include_directories(wind_png SYSTEM PUBLIC "${WIND_DEPS_DIR}/lodepng")

set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)
set(SDL_TESTS OFF)
set(SDL_EXAMPLES OFF)
set(SDL_INSTALL OFF)
set(SDL_VULKAN ON)
set(SDL_GPU OFF)
set(SDL_RENDER OFF)
# A source archive has no .git of its own. SDL would otherwise use the enclosing
# engine revision, or a different string in an exported source tree.
file(READ "${PROJECT_SOURCE_DIR}/deps.lock.json" wind_lock)
string(JSON sdl_commit GET "${wind_lock}" dependencies sdl commit)
set(SDL_REVISION "SDL-${sdl_commit}" CACHE STRING "Pinned SDL source revision" FORCE)
add_subdirectory("${WIND_DEPS_DIR}/sdl" vendor/sdl EXCLUDE_FROM_ALL SYSTEM)

set(imgui "${WIND_DEPS_DIR}/imgui")
add_library(wind_imgui STATIC "${imgui}/imgui.cpp" "${imgui}/imgui_widgets.cpp"
  "${imgui}/imgui_draw.cpp" "${imgui}/imgui_tables.cpp" "${imgui}/backends/imgui_impl_sdl3.cpp")
target_include_directories(wind_imgui SYSTEM PUBLIC "${imgui}" "${imgui}/backends")
target_link_libraries(wind_imgui PUBLIC SDL3::SDL3-static)

find_program(WIND_SPIRV_VAL spirv-val REQUIRED)
set(slangc "${WIND_DEPS_DIR}/slang/bin/slangc")
function(wind_shader source stage entry)
  set(spv "${CMAKE_CURRENT_BINARY_DIR}/shaders/${entry}.spv")
  set(header "${CMAKE_CURRENT_BINARY_DIR}/shaders/${entry}.hpp")
  add_custom_command(OUTPUT "${header}" "${spv}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${slangc}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}" -entry "${entry}"
            -stage "${stage}" -target spirv -profile spirv_1_6 -emit-spirv-directly
            -fvk-use-entrypoint-name -O3 -o "${spv}"
    COMMAND "${WIND_SPIRV_VAL}" --target-env vulkan1.3 "${spv}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/embed_spirv.py"
            "${entry}" "${spv}" "${header}"
    DEPENDS "${source}" "${slangc}" "${PROJECT_SOURCE_DIR}/scripts/embed_spirv.py" ${ARGN}
    VERBATIM)
  set_property(DIRECTORY APPEND PROPERTY WIND_SHADER_HEADERS "${header}")
endfunction()

# Supply the editor backend with a guarded Vulkan function table at startup.
target_sources(wind_imgui PRIVATE "${imgui}/backends/imgui_impl_vulkan.cpp")
target_compile_definitions(wind_imgui PUBLIC IMGUI_IMPL_VULKAN_NO_PROTOTYPES)
target_include_directories(wind_imgui SYSTEM PRIVATE "${WIND_DEPS_DIR}/vulkan-headers/include")
