function(placement_test target)
  add_executable(${target} ${ARGN})
  wind_target(${target})
  target_compile_options(${target} PRIVATE -fno-fast-math -ffp-contract=off -fno-associative-math)
  target_link_libraries(${target} PRIVATE placement_core)
endfunction()

placement_test(placement_tests main.cpp geometry.cpp bridge.cpp replay.cpp)
foreach(suite path props bridge rest)
  add_test(NAME placement.${suite} COMMAND placement_tests ${suite})
endforeach()
add_test(NAME placement.replay COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/replay.py"
         "$<TARGET_FILE:placement_tests>")
if(WIND_SANITIZER STREQUAL "address,undefined")
  add_test(NAME placement.allocations COMMAND placement_tests allocations)
endif()

placement_test(placement_bench benchmark.cpp)
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_test(NAME placement.budget COMMAND placement_bench)
  set_tests_properties(placement.budget PROPERTIES RUN_SERIAL TRUE)
endif()

placement_test(placement_jolt_tests jolt.cpp)
target_link_libraries(placement_jolt_tests PRIVATE Jolt::Jolt)
add_test(NAME placement.jolt COMMAND placement_jolt_tests)

placement_test(meadow_bench meadow_bench.cpp)
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_test(NAME placement.meadow_budget COMMAND meadow_bench)
  set_tests_properties(placement.meadow_budget PROPERTIES RUN_SERIAL TRUE)
endif()

placement_test(meadow_packer_tests meadow_packer_tests.cpp)
add_test(NAME placement.meadow COMMAND meadow_packer_tests acceptance)
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_test(NAME placement.meadow_all_rays COMMAND meadow_packer_tests all-rays)
endif()
add_test(NAME placement.meadow_replay COMMAND "${Python3_EXECUTABLE}"
         "${CMAKE_CURRENT_SOURCE_DIR}/meadow_replay.py" "$<TARGET_FILE:meadow_packer_tests>")

placement_test(layout_tests layout.cpp)
add_test(NAME placement.layout COMMAND layout_tests "${PROJECT_SOURCE_DIR}/examples/bridge")
placement_test(bridge_physics bridge_physics.cpp)
target_link_libraries(bridge_physics PRIVATE sim_core)
add_test(NAME placement.contact_impulse COMMAND bridge_physics impulse)
add_test(NAME placement.submerged COMMAND bridge_physics water "${PROJECT_SOURCE_DIR}/examples/water/scene.json")
add_test(NAME placement.bridge_run COMMAND bridge_physics "${PROJECT_SOURCE_DIR}/examples/bridge/scene.json")
add_test(NAME placement.bridge_replay COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/replay.py"
         "$<TARGET_FILE:bridge_physics>")

placement_test(grass_field_tests grass_field.cpp)
target_link_libraries(grass_field_tests PRIVATE sim_core)
foreach(suite roll controls)
  add_test(NAME placement.grass_${suite} COMMAND grass_field_tests
           "${PROJECT_SOURCE_DIR}/examples/grass/scene.json" ${suite})
endforeach()

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_test(NAME placement.grass_anchors COMMAND grass_field_tests
           "${PROJECT_SOURCE_DIR}/examples/grass/scene.json" anchors)
  set_tests_properties(placement.grass_anchors PROPERTIES RUN_SERIAL TRUE)
endif()

placement_test(meadow_allocations meadow_allocations.cpp)
placement_test(meadow_ring_tests meadow_ring_tests.cpp)
if(NOT WIND_SANITIZER STREQUAL "address,undefined")
  foreach(symbol malloc calloc realloc aligned_alloc posix_memalign _Znwm _Znam _ZnwmSt11align_val_t _ZnamSt11align_val_t)
    target_link_options(meadow_allocations PRIVATE "LINKER:--wrap=${symbol}")
    target_link_options(meadow_ring_tests PRIVATE "LINKER:--wrap=${symbol}")
    target_link_options(grass_field_tests PRIVATE "LINKER:--wrap=${symbol}")
    target_link_options(bridge_physics PRIVATE "LINKER:--wrap=${symbol}")
  endforeach()
endif()
add_test(NAME placement.meadow_allocations COMMAND meadow_allocations)
add_test(NAME placement.meadow_ring COMMAND meadow_ring_tests)

add_test(NAME placement.cpu_links
  COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_cpu.py"
          "$<TARGET_FILE:placement_core>" "$<TARGET_FILE:placement_tests>"
          "$<TARGET_FILE:placement_bench>" "$<TARGET_FILE:placement_jolt_tests>"
          "$<TARGET_FILE:meadow_packer_tests>" "$<TARGET_FILE:meadow_bench>"
          "$<TARGET_FILE:grass_field_tests>" "$<TARGET_FILE:meadow_allocations>"
          "$<TARGET_FILE:meadow_ring_tests>" "$<TARGET_FILE:layout_tests>" "$<TARGET_FILE:bridge_physics>")
