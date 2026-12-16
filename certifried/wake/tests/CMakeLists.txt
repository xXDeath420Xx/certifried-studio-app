cmake_minimum_required(VERSION 3.28...3.30)

# Unit tests for the listener's core (certifried-wake-core): no model, no mic, no clock. Built only with CF_BUILD_TESTS;
# not installed. They share the bridge's CHECK macros. fixtures/: the model's bpe.vocab and sherpa-onnx text2token's
# raw -> pieces pairs (fixtures/ORIGIN.txt says where they come from).
add_custom_target(certifried-wake-tests)
set_target_properties(certifried-wake-tests PROPERTIES FOLDER certifried/tests)

# core: wake-core-test.cpp (Task 4). capture-rules, listener-rules: the program's pure parts (Task 5): which mic to open
# after a failure and when; the command line, the tray's words, the --file line, keywords vs. tokens, the shared names.
foreach(test_name IN ITEMS core capture-rules listener-rules)
  set(test_target "certifried-test-wake-${test_name}")
  if(test_name STREQUAL "core")
    set(test_source wake-core-test.cpp)
  else()
    set(test_source ${test_name}-test.cpp)
  endif()
  add_executable(${test_target} ${test_source} ../../plugins/certifried-bridge/tests/check.hpp)
  target_include_directories(${test_target} PRIVATE ../../plugins/certifried-bridge/tests)
  target_link_libraries(${test_target} PRIVATE certifried-wake-core)
  target_compile_definitions(${test_target} PRIVATE CF_WAKE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
  set_target_properties(${test_target} PROPERTIES FOLDER certifried/tests)
  add_dependencies(certifried-wake-tests ${test_target})
  add_test(NAME certifried-wake-${test_name} COMMAND ${test_target})
endforeach()
