cmake_minimum_required(VERSION 3.28...3.30)

# The performance guard (stage 3). Task 3.1: the pure core (tier table, recommendations, findings), which has no OBS and
# no Qt so its unit tests build and run on their own. Task 3.2 adds the PC-facts probes and live stats, Task 3.3 the
# live monitor, the dock and the performance_guard_latest proc handler; they consume guard-core's PcFacts,
# Recommendation, StatsWindow, TempHistory and analyze().
add_library(performance-guard-core STATIC)
target_sources(
  performance-guard-core
  PRIVATE
    src/core/findings.cpp
    src/core/findings.hpp
    src/core/pc-facts.hpp
    src/core/tiers.cpp
    src/core/tiers.hpp
)
target_include_directories(performance-guard-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/core")
target_compile_features(performance-guard-core PUBLIC cxx_std_17)
set_target_properties(performance-guard-core PROPERTIES FOLDER certifried)

# The plugin module. Nothing but the module entry yet (3.3 fills it in); it exists now so the package overlay
# (build/ours.json lists obs-plugins/64bit/performance-guard.dll) has its file from the first stage-3 build on.
add_library(performance-guard MODULE)
target_sources(performance-guard PRIVATE src/plugin-main.cpp)
target_link_libraries(performance-guard PRIVATE performance-guard-core OBS::libobs)

configure_file(cmake/windows/obs-module.rc.in performance-guard.rc)
target_sources(performance-guard PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/performance-guard.rc")

set_target_properties(performance-guard PROPERTIES FOLDER certifried PREFIX "")

# Install layout: same as certifried-bridge (see its CMakeLists.txt): <app>/obs-plugins/64bit/, which the official
# obs.dll's plugin manager scans next to the app and which belongs to our install only.
set(CF_GUARD_DESTINATION "obs-plugins/64bit")

install(TARGETS performance-guard LIBRARY DESTINATION "${CF_GUARD_DESTINATION}" COMPONENT Runtime)
install(
  FILES "$<TARGET_PDB_FILE:performance-guard>"
  CONFIGURATIONS RelWithDebInfo Debug Release
  DESTINATION "${CF_GUARD_DESTINATION}"
  COMPONENT Runtime
  OPTIONAL
)

add_custom_command(
  TARGET performance-guard
  POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_GUARD_DESTINATION}"
  COMMAND
    "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:performance-guard>"
    "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_GUARD_DESTINATION}"
  COMMAND
    "${CMAKE_COMMAND}" -E $<IF:$<CONFIG:Debug,RelWithDebInfo,Release>,copy_if_different,true>
    "$<TARGET_PDB_FILE:performance-guard>" "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_GUARD_DESTINATION}"
  COMMENT "Copy performance-guard to the rundir"
  VERBATIM
)

if(CF_BUILD_TESTS)
  add_subdirectory(tests)
endif()
