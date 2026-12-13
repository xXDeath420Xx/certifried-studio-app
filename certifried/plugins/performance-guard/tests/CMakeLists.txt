cmake_minimum_required(VERSION 3.28...3.30)

# Unit tests for the guard core (performance-guard-core): no OBS, no Qt. Built only with CF_BUILD_TESTS; not installed.
# They share the bridge's CHECK macros.
add_custom_target(performance-guard-tests)
set_target_properties(performance-guard-tests PROPERTIES FOLDER certifried/tests)

foreach(test_name IN ITEMS tiers findings)
  set(test_target "certifried-test-guard-${test_name}")
  add_executable(${test_target} ${test_name}-test.cpp ../../certifried-bridge/tests/check.hpp)
  target_include_directories(${test_target} PRIVATE ../../certifried-bridge/tests)
  target_link_libraries(${test_target} PRIVATE performance-guard-core)
  set_target_properties(${test_target} PROPERTIES FOLDER certifried/tests)
  add_dependencies(performance-guard-tests ${test_target})
  add_test(NAME certifried-guard-${test_name} COMMAND ${test_target})
endforeach()
