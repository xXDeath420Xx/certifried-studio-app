cmake_minimum_required(VERSION 3.28...3.30)

# The performance guard (stage 3). Task 3.1: the pure core (tier table, recommendations, findings), which has no OBS and
# no Qt so its unit tests build and run on their own. Task 3.2: the read-only probes (PC facts, live stats, Windows
# checks; src/probes/probes.hpp) and their pure rules (src/core/probe-rules.hpp). Task 3.3: the fixes' rules, auto
# mode, notices' limiter and the performance_guard_latest JSON (src/core/fix-rules.hpp), and in the module the live
# monitor, the dock and the proc handler; they consume guard-core's PcFacts, Recommendation, StatsWindow, TempHistory
# and analyze().
add_library(performance-guard-core STATIC)
target_sources(
  performance-guard-core
  PRIVATE
    src/core/findings.cpp
    ../../shared/output-busy.hpp
    src/core/findings.hpp
    src/core/fix-rules.cpp
    src/core/fix-rules.hpp
    src/core/module-notices.cpp
    src/core/module-notices.hpp
    src/core/pc-facts.hpp
    src/core/plugin-rules.cpp
    src/core/plugin-rules.hpp
    src/core/probe-rules.cpp
    src/core/probe-rules.hpp
    src/core/tiers.cpp
    src/core/tiers.hpp
    ../../shared/elevation.hpp
    ../../shared/path-rules.hpp
)
# certifried/shared/output-busy.hpp: the "outputs busy" rule shared with the frontend's rule G01 (header-only).
# certifried/shared/elevation.hpp (Task 3.4): the "Restart elevated" hand-off shared with the frontend's rules E01/E02.
target_include_directories(
  performance-guard-core
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/core" "${CMAKE_CURRENT_SOURCE_DIR}/../../shared"
)
# nlohmann_json (header-only; the bridge's core uses it too): Task 4.2 reads the Plugin Manager's modules.json and the
# scene collection JSON (src/core/module-notices.cpp).
find_package(nlohmann_json 3.11 REQUIRED)
target_link_libraries(performance-guard-core PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(performance-guard-core PUBLIC cxx_std_17)
set_target_properties(performance-guard-core PROPERTIES FOLDER certifried)

# The read-only probes that need no OBS (Task 3.2): DXGI adapters and video memory, PDH GPU utilisation, NVML
# temperature (nvml.dll from the NVIDIA driver, loaded at run time, never shipped), the registry/power-plan/free-space
# readers, and the pinned worker thread they use. Separate from the module so tests/probes-live-test.cpp can run them on
# the real machine (CI's WARP runner and a developer PC).
add_library(performance-guard-probes STATIC)
target_sources(
  performance-guard-probes
  PRIVATE
    src/probes/dxgi-probe.cpp
    src/probes/dxgi-probe.hpp
    src/probes/nvml.cpp
    src/probes/nvml.hpp
    src/probes/pdh-gpu.cpp
    src/probes/pdh-gpu.hpp
    src/probes/pinned-thread.cpp
    src/probes/pinned-thread.hpp
    src/probes/win-util.hpp
    src/probes/windows-checks.cpp
    src/probes/windows-checks.hpp
)
target_include_directories(performance-guard-probes PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/probes")
target_link_libraries(performance-guard-probes PUBLIC performance-guard-core PRIVATE dxgi pdh powrprof advapi32 shell32 ole32)
set_target_properties(performance-guard-probes PROPERTIES FOLDER certifried)

# The plugin module: the probes that call libobs (encoders, OBS's stats, which adapter OBS renders on, the recording
# folder), and (Task 3.3) the live monitor, the fixes and auto mode, optional sources, the "Performance" dock and
# notices (Qt widgets), the performance_guard_latest proc handler and the CF_SMOKE vendor (obs-websocket's
# header-only API, as the bridge uses it); (Task 3.4) the GPU priority explanation with "Restart elevated"
# (ShellExecuteExW runas) and the third-party plugins view.
find_package(Qt6 REQUIRED Core Widgets)
add_library(performance-guard MODULE)
target_sources(
  performance-guard
  PRIVATE
    src/elevation.cpp
    src/elevation.hpp
    src/fixes.cpp
    src/fixes.hpp
    src/modules.cpp
    src/modules.hpp
    src/monitor.cpp
    src/monitor.hpp
    src/optional-sources.cpp
    src/optional-sources.hpp
    src/plugin-main.cpp
    src/plugins-view.cpp
    src/plugins-view.hpp
    src/probes/encoders.cpp
    src/probes/encoders.hpp
    src/probes/obs-stats.cpp
    src/probes/obs-stats.hpp
    src/probes/probes.cpp
    src/probes/probes.hpp
    src/smoke-vendor.cpp
    src/smoke-vendor.hpp
    src/ui/notices.cpp
    src/ui/notices.hpp
    src/ui/status-dock.cpp
    src/ui/status-dock.hpp
)
target_include_directories(
  performance-guard
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/plugins/obs-websocket/lib"
)
target_link_libraries(
  performance-guard
  PRIVATE
    performance-guard-core
    performance-guard-probes
    OBS::libobs
    OBS::frontend-api
    Qt::Core
    Qt::Widgets
    d3d11
    dxgi
    ole32
    shell32
)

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
