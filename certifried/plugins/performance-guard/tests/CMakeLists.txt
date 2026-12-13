cmake_minimum_required(VERSION 3.28...3.30)

# Unit tests for the guard core (performance-guard-core: tiers, findings, and the probes' pure rules in windows-checks
# and probes): no OBS, no Qt. Built only with CF_BUILD_TESTS; not installed. They share the bridge's CHECK macros.
add_custom_target(performance-guard-tests)
set_target_properties(performance-guard-tests PROPERTIES FOLDER certifried/tests)

# plugins (Task 3.4): the plugins view's and the GPU priority explanation's rules. elevation (Task 3.4):
# certifried/shared/elevation.hpp, the "Restart elevated" hand-off, with real processes (the test spawns copies of itself).
# module-notices (Task 4.2): the notice when a scene uses a module turned off in Plugin Manager, against the fixtures in
# fixtures/module-notices (a Plugin Manager modules.json and a scene collection as OBS saves them).
foreach(test_name IN ITEMS tiers findings windows-checks probes fixes plugins elevation module-notices)
  set(test_target "certifried-test-guard-${test_name}")
  add_executable(${test_target} ${test_name}-test.cpp ../../certifried-bridge/tests/check.hpp)
  target_include_directories(${test_target} PRIVATE ../../certifried-bridge/tests)
  target_link_libraries(${test_target} PRIVATE performance-guard-core)
  set_target_properties(${test_target} PROPERTIES FOLDER certifried/tests)
  add_dependencies(performance-guard-tests ${test_target})
  add_test(NAME certifried-guard-${test_name} COMMAND ${test_target})
endforeach()
target_compile_definitions(
  certifried-test-guard-module-notices
  PRIVATE CF_MODULE_NOTICES_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/module-notices"
          CF_SMOKE_FIXTURE_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/../../../tests/smoke/fixture/config/certifried-studio-app"
)

# The OBS-free probes on the real machine (DXGI, PDH, NVML when there is an NVIDIA GPU, registry, power plan, free space
# and its timeout). Asserts only what holds on every Windows PC, including CI's WARP runner.
add_executable(certifried-test-guard-probes-live probes-live-test.cpp ../../certifried-bridge/tests/check.hpp)
target_include_directories(certifried-test-guard-probes-live PRIVATE ../../certifried-bridge/tests)
target_link_libraries(certifried-test-guard-probes-live PRIVATE performance-guard-probes)
set_target_properties(certifried-test-guard-probes-live PROPERTIES FOLDER certifried/tests)
add_dependencies(performance-guard-tests certifried-test-guard-probes-live)
add_test(NAME certifried-guard-probes-live COMMAND certifried-test-guard-probes-live)
