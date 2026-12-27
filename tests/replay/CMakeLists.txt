find_package(Threads REQUIRED)
add_executable(replay_tests main.cpp save.cpp jolt.cpp)
wind_target(replay_tests)
target_compile_options(replay_tests PRIVATE -fno-fast-math -ffp-contract=off -fno-associative-math)
target_link_libraries(replay_tests PRIVATE replay_core Threads::Threads)

add_test(NAME replay.cpu_links
  COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/check_cpu.py"
          "$<TARGET_FILE:replay_core>" "$<TARGET_FILE:replay_tests>")
foreach(suite cameras tape)
  add_test(NAME replay.${suite} COMMAND replay_tests ${suite})
endforeach()
foreach(suite save processes loaded_release)
  add_test(NAME replay.${suite}
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/contracts.py"
            "$<TARGET_FILE:replay_tests>" ${suite})
  set_tests_properties(replay.${suite} PROPERTIES TIMEOUT 60)
endforeach()
