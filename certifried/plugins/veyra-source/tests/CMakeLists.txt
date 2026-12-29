cmake_minimum_required(VERSION 3.28...3.30)

# Unit tests for the Veyra source (Task 5.4). Built only with CF_BUILD_TESTS; nothing here is installed. They share the
# bridge's CHECK macros.
add_custom_target(veyra-source-tests)
set_target_properties(veyra-source-tests PROPERTIES FOLDER certifried/tests)

# header-check: the shared header's rules, timing and status text. control-rules: the bridge's, the control API's and
# the guard's answers, and the gating. loopback-http: certifried/shared/loopback-http.hpp against a server in the test.
# capture-arbiter (fix round 1): several sources sharing one capture. rest-gate: when a shown source may rest.
foreach(test_name IN ITEMS header-check control-rules loopback-http capture-arbiter rest-gate)
  set(test_target "certifried-test-veyra-${test_name}")
  add_executable(${test_target} ${test_name}-test.cpp ../../certifried-bridge/tests/check.hpp)
  target_include_directories(${test_target} PRIVATE ../../certifried-bridge/tests)
  target_link_libraries(${test_target} PRIVATE veyra-source-core)
  set_target_properties(${test_target} PROPERTIES FOLDER certifried/tests)
  add_dependencies(veyra-source-tests ${test_target})
  add_test(NAME certifried-veyra-${test_name} COMMAND ${test_target})
endforeach()
target_link_libraries(certifried-test-veyra-loopback-http PRIVATE ws2_32)

# The test producer: the producer side of the fork's shared-texture protocol (SharedFrameHeader.h) on D3D12, modelled
# on the fork's Task 5.1 test helper (tests/unit/SharedTextureOutputTests.cpp, Producer). A separate process, so the
# test can kill it mid-frame; the CI smoke test runs it too (tests/smoke/smoke.mjs --veyra-producer).
add_executable(cf-veyra-test-producer test-producer.cpp)
target_link_libraries(cf-veyra-test-producer PRIVATE veyra-source-core d3d12 dxgi)
set_target_properties(cf-veyra-test-producer PROPERTIES FOLDER certifried/tests)
add_dependencies(veyra-source-tests cf-veyra-test-producer)

# frame-reader: src/frame-reader.cpp (the source's D3D11 side) on a D3D11 device against the test producer: open, wait,
# copy, a new size, a new session, the producer killed mid-frame, a different adapter. WARP, or the first hardware
# adapter as well when there is one (CI runners have none).
add_executable(certifried-test-veyra-frame-reader frame-reader-test.cpp ../../certifried-bridge/tests/check.hpp)
target_include_directories(certifried-test-veyra-frame-reader PRIVATE ../../certifried-bridge/tests)
target_link_libraries(certifried-test-veyra-frame-reader PRIVATE veyra-source-reader d3d11 dxgi)
target_compile_definitions(
  certifried-test-veyra-frame-reader
  PRIVATE CF_VEYRA_TEST_PRODUCER="$<TARGET_FILE:cf-veyra-test-producer>"
)
add_dependencies(certifried-test-veyra-frame-reader cf-veyra-test-producer)
set_target_properties(certifried-test-veyra-frame-reader PROPERTIES FOLDER certifried/tests)
add_dependencies(veyra-source-tests certifried-test-veyra-frame-reader)
add_test(NAME certifried-veyra-frame-reader COMMAND certifried-test-veyra-frame-reader)
