cmake_minimum_required(VERSION 3.28...3.30)

# Unit tests for the bridge's pure logic (certifried-bridge-core). Built only with CF_BUILD_TESTS; nothing here is
# installed. The updater tests are test-<name>.cpp; the studio-engine tests are <name>-test.cpp.

add_custom_target(certifried-bridge-tests)
set_target_properties(certifried-bridge-tests PROPERTIES FOLDER certifried/tests)

set(_cf_tests version releases update-store frame backoff host-link engine-config shell-rules dock-rules tray-rules accelerator service-rules resampler mic-rules tones sound-rules)
foreach(test_name IN LISTS _cf_tests)
  set(test_target "certifried-test-${test_name}")
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test-${test_name}.cpp")
    set(test_source "test-${test_name}.cpp")
  else()
    set(test_source "${test_name}-test.cpp")
  endif()
  add_executable(${test_target} ${test_source} check.hpp)
  target_link_libraries(${test_target} PRIVATE certifried-bridge-core)
  target_compile_definitions(${test_target} PRIVATE CF_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
  set_target_properties(${test_target} PROPERTIES FOLDER certifried/tests)
  add_dependencies(certifried-bridge-tests ${test_target})

  add_test(NAME certifried-${test_name} COMMAND ${test_target})
  # Qt6Core.dll lives in the obs-deps Qt folder; put it on PATH for the test run only.
  set_tests_properties(
    certifried-${test_name}
    PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt::Core>"
  )
endforeach()
