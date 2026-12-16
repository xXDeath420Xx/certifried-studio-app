cmake_minimum_required(VERSION 3.28...3.30)

# certifried-wake.exe, the wake listener (wake-to-open design A, certifried/docs/specs/2026-12-16-wake-to-open-design.md).
# Added from certifried/plugins/CMakeLists.txt (add_subdirectory(../wake wake)), so it is configured in the same build
# as the plugins and its tests run in the same ctest tree (build_x64/certifried/plugins/wake). Windows only.
#
# Task 4: the pure core (certifried-wake-core): the keywords and their word pieces, wake.json, when to listen, and the
# hit/launch state. It has no sherpa-onnx and no Win32, so its unit tests build and run on their own.

add_library(certifried-wake-core STATIC)
target_sources(certifried-wake-core PRIVATE src/wake-core.cpp src/wake-core.hpp)
target_include_directories(certifried-wake-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
# nlohmann_json (header-only; the bridge's core writes the same wake.json with it).
find_package(nlohmann_json 3.11 REQUIRED)
target_link_libraries(certifried-wake-core PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(certifried-wake-core PUBLIC cxx_std_17)
set_target_properties(certifried-wake-core PROPERTIES FOLDER certifried)

# Task 6a: the sherpa-onnx library and the model (cmake/sherpa-onnx.cmake). It defines cf_sherpa_onnx and the CF_WAKE_*
# variables only when CF_WAKE_DEPS_DIR holds what certifried/build/wake-deps.mjs wrote. certifried-wake.exe (Task 5)
# is added only then (if(CF_WAKE_DEPS_FOUND)), so a build without the dependencies still works.
include(cmake/sherpa-onnx.cmake)

if(CF_BUILD_TESTS)
  add_subdirectory(tests)
endif()
