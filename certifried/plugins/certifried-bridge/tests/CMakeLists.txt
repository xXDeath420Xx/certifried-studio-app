cmake_minimum_required(VERSION 3.28...3.30)

# Unit tests for the pure updater logic. Built only with CF_BUILD_TESTS; nothing here is installed.

add_custom_target(certifried-bridge-tests)
set_target_properties(certifried-bridge-tests PROPERTIES FOLDER certifried/tests)

foreach(test_name IN ITEMS version releases update-store)
  set(test_target "certifried-test-${test_name}")
  add_executable(${test_target} test-${test_name}.cpp check.hpp)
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
