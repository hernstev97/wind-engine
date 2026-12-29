# Use the pinned sources, including both parser dependencies. Never fetch at configure time.
set(deps "${WIND_DEPS_DIR}")
add_library(wind_simdjson STATIC "${deps}/simdjson/singleheader/simdjson.cpp")
target_include_directories(wind_simdjson SYSTEM PUBLIC "${deps}/simdjson/singleheader")
add_library(simdjson::simdjson ALIAS wind_simdjson)
add_library(wind_simdutf STATIC "${deps}/simdutf/src/simdutf.cpp")
target_include_directories(wind_simdutf SYSTEM PUBLIC "${deps}/simdutf/include"
                            PRIVATE "${deps}/simdutf/src")
add_library(simdutf::simdutf ALIAS wind_simdutf)
set(FASTGLTF_DOWNLOAD_SIMDJSON OFF)
set(FASTGLTF_DOWNLOAD_SIMDUTF OFF)
set(FASTGLTF_ENABLE_INSTALL OFF)
add_subdirectory("${deps}/fastgltf" vendor/fastgltf EXCLUDE_FROM_ALL SYSTEM)
# In both upstream quicksorts a zero rotation shifts a uint32_t by 32.
# Keep the verified source intact and mark the generated, corrected copy.
file(READ "${deps}/mikktspace/mikktspace.c" mikk)
string(REGEX MATCHALL "uSeed>>[(]32-t[)]" sites "${mikk}")
list(LENGTH sites site_count)
if(NOT site_count EQUAL 2)
  message(FATAL_ERROR "Review MikkTSpace rotate correction after dependency updates")
endif()
string(REPLACE "uSeed>>(32-t)" "uSeed>>((32-t)&31)" mikk "${mikk}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mikk_corrected.c"
  CONTENT "/* Wind Engine modification: defined zero rotations in both quicksorts. */\n${mikk}")
add_library(wind_mikk STATIC "${CMAKE_CURRENT_BINARY_DIR}/mikk_corrected.c")
target_include_directories(wind_mikk SYSTEM PUBLIC "${deps}/mikktspace")

add_executable(wind_import main.cpp lod.cpp)
wind_target(wind_import)
target_link_libraries(wind_import PRIVATE wind_assets fastgltf::fastgltf wind_mikk wind_json)
target_include_directories(wind_import PRIVATE "${PROJECT_SOURCE_DIR}/engine/common")
if(BUILD_TESTING)
  add_executable(meshlet_tests test_meshlet.cpp)
  wind_target(meshlet_tests)
  target_link_libraries(meshlet_tests PRIVATE wind_assets)
  add_test(NAME assets.meshlets COMMAND meshlet_tests)
  add_executable(rock_tests test_proxy.cpp)
  wind_target(rock_tests)
  target_link_libraries(rock_tests PRIVATE wind_assets)
  if(IS_DIRECTORY "${PROJECT_SOURCE_DIR}/.cache/pbr/imported")
    add_test(NAME assets.meshlet_scans COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/test_meshlet_scans.py" "$<TARGET_FILE:wind_import>"
      "${PROJECT_SOURCE_DIR}/.cache/pbr/imported")
    add_test(NAME assets.nature COMMAND "${Python3_EXECUTABLE}" -B
      "${PROJECT_SOURCE_DIR}/scripts/test_nature_assets.py" "$<TARGET_FILE:wind_import>")
    add_test(NAME assets.proxy COMMAND rock_tests "${PROJECT_SOURCE_DIR}/.cache/pbr/imported")
  endif()
  add_test(NAME assets.import COMMAND "${Python3_EXECUTABLE}" -B
    "${PROJECT_SOURCE_DIR}/scripts/test_import.py" "$<TARGET_FILE:wind_import>")
  add_test(NAME assets.cpu_links COMMAND "${Python3_EXECUTABLE}"
    "${PROJECT_SOURCE_DIR}/scripts/check_cpu.py" "$<TARGET_FILE:wind_import>")
  if(EXISTS "${PROJECT_SOURCE_DIR}/.cache/pbr/source/manifest.json")
    add_test(NAME assets.scan COMMAND "${Python3_EXECUTABLE}" -B
      "${PROJECT_SOURCE_DIR}/scripts/test_scan.py" "$<TARGET_FILE:wind_import>")
  endif()
endif()
