cmake_minimum_required(VERSION 3.28...3.30)

find_package(Qt6 REQUIRED Core Widgets Network)
find_package(nlohmann_json 3.11 REQUIRED)

# Pure logic with no libobs, so the unit tests link without OBS: the updater (versions, GitHub release JSON,
# pending/installed bookkeeping, SHA-256) and the studio-engine link (frames, restart backoff, host methods and
# message routing, handshake and engine-log lines).
add_library(certifried-bridge-core STATIC)
target_sources(
  certifried-bridge-core
  PRIVATE
    src/engine/backoff.cpp
    src/engine/backoff.hpp
    src/engine/engine-config.cpp
    src/engine/engine-config.hpp
    src/engine/frame.cpp
    src/engine/frame.hpp
    src/engine/host-link.cpp
    src/engine/host-link.hpp
    src/engine/host-methods.cpp
    src/engine/host-methods.hpp
    src/engine/shell-rules.cpp
    src/engine/shell-rules.hpp
    src/updater/releases.cpp
    src/updater/releases.hpp
    src/updater/update-store.cpp
    src/updater/update-store.hpp
    src/updater/version.cpp
    src/updater/version.hpp
)
target_include_directories(certifried-bridge-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(certifried-bridge-core PUBLIC Qt::Core nlohmann_json::nlohmann_json)
set_target_properties(certifried-bridge-core PROPERTIES FOLDER certifried)

# The plugin itself.
add_library(certifried-bridge MODULE)
target_sources(
  certifried-bridge
  PRIVATE
    src/engine/host-shell.cpp
    src/engine/host-shell.hpp
    src/engine/supervisor.cpp
    src/engine/supervisor.hpp
    src/plugin-main.cpp
    src/updater/updater.cpp
    src/updater/updater.hpp
    src/updater/updates-dialog.cpp
    src/updater/updates-dialog.hpp
)
target_compile_definitions(
  certifried-bridge
  PRIVATE CF_UPDATE_REPO="${CF_UPDATE_REPO}" CF_BRIDGE_VERSION="${OBS_VERSION}"
)
target_link_libraries(
  certifried-bridge
  PRIVATE certifried-bridge-core OBS::libobs OBS::frontend-api Qt::Widgets Qt::Network bcrypt
)

configure_file(cmake/windows/obs-module.rc.in certifried-bridge.rc)
target_sources(certifried-bridge PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/certifried-bridge.rc")

set_target_properties(certifried-bridge PROPERTIES FOLDER certifried PREFIX "" AUTOMOC ON)

# Install layout. The package ships the official obs.dll, which loads `core/<module>/` only for
# the core modules compiled into it (libobs/obs-core-modules.c), so a module in
# core/certifried-bridge/ would never load. The frontend's plugin manager also scans the legacy
# path next to the app (frontend/plugin-manager/PluginModuleLoader_Windows.cpp):
#   binary: <app>/obs-plugins/64bit/<module>.dll   data: <app>/data/obs-plugins/<module>/
# That folder belongs to our install only, unlike C:\ProgramData\obs-studio\plugins, which stock
# OBS shares (spec 10.4). set_target_properties_obs() can only install to core/<module>/, so the
# install and rundir copies are written out here.
set(CF_BRIDGE_DESTINATION "obs-plugins/64bit")

install(TARGETS certifried-bridge LIBRARY DESTINATION "${CF_BRIDGE_DESTINATION}" COMPONENT Runtime)
install(
  FILES "$<TARGET_PDB_FILE:certifried-bridge>"
  CONFIGURATIONS RelWithDebInfo Debug Release
  DESTINATION "${CF_BRIDGE_DESTINATION}"
  COMPONENT Runtime
  OPTIONAL
)

add_custom_command(
  TARGET certifried-bridge
  POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_BRIDGE_DESTINATION}"
  COMMAND
    "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:certifried-bridge>"
    "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_BRIDGE_DESTINATION}"
  COMMAND
    "${CMAKE_COMMAND}" -E $<IF:$<CONFIG:Debug,RelWithDebInfo,Release>,copy_if_different,true>
    "$<TARGET_PDB_FILE:certifried-bridge>" "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_BRIDGE_DESTINATION}"
  COMMENT "Copy certifried-bridge to the rundir"
  VERBATIM
)

# Qt 6 loads TLS from a plugin. OBS bundles no Qt "tls" plugins (find_qt_plugins in
# cmake/common/helpers_common.cmake) and the official package has no bin/64bit/tls/, so without
# this the updater's HTTPS requests fail with "No functional TLS backend". Ship the Schannel
# backend from the same obs-deps Qt build (Windows' own TLS; no extra dependencies).
get_target_property(_cf_qt_core_location Qt6::Core IMPORTED_LOCATION_RELEASE)
if(NOT _cf_qt_core_location)
  get_target_property(_cf_qt_core_location Qt6::Core IMPORTED_LOCATION)
endif()
cmake_path(GET _cf_qt_core_location PARENT_PATH _cf_qt_bin)
set(CF_QT_TLS_BACKEND "${_cf_qt_bin}/../plugins/tls/qschannelbackend.dll")
cmake_path(NORMAL_PATH CF_QT_TLS_BACKEND)
if(NOT EXISTS "${CF_QT_TLS_BACKEND}")
  message(FATAL_ERROR "Qt TLS backend not found at ${CF_QT_TLS_BACKEND}; the updater needs it for HTTPS")
endif()

install(FILES "${CF_QT_TLS_BACKEND}" DESTINATION "${OBS_EXECUTABLE_DESTINATION}/tls" COMPONENT Runtime)
add_custom_command(
  TARGET certifried-bridge
  POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/tls"
  COMMAND
    "${CMAKE_COMMAND}" -E copy_if_different "${CF_QT_TLS_BACKEND}"
    "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/tls"
  COMMENT "Copy the Qt Schannel TLS backend to the rundir"
  VERBATIM
)

message(STATUS "CertiFried bridge: updater reads https://api.github.com/repos/${CF_UPDATE_REPO}/releases")

if(CF_BUILD_TESTS)
  add_subdirectory(tests)
endif()
