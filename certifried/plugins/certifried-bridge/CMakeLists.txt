cmake_minimum_required(VERSION 3.28...3.30)

find_package(Qt6 REQUIRED Core Widgets Network)
find_package(nlohmann_json 3.11 REQUIRED)
# Studio's sounds (Task 2.10) decode with the FFmpeg OBS's own build uses (.deps, FFmpeg 8): the import libraries bind to
# avcodec-62.dll, avformat-62.dll, avutil-60.dll and swresample-6.dll, the very DLLs the official package ships in
# bin/64bit (n8.1.2), so the app ships no second copy.
find_package(FFmpeg 8.0 REQUIRED COMPONENTS avcodec avformat avutil swresample)

# Pure logic with no libobs, so the unit tests link without OBS: the updater (versions, GitHub release JSON,
# pending/installed bookkeeping, SHA-256), the studio-engine link (frames, restart backoff, host methods and
# message routing, handshake and engine-log lines), the docks' and tray items' rules, and the native services' request
# shapes, Electron accelerators and link rules (Task 2.8), the voice mic tap's resampler and rules (Task 2.9), and the
# sound output's request shapes, device choice, session cookie, mix and PC feedback tones (Task 2.10), and
# obs-websocket's config.json: server on, a password, the person's own port and password kept (Task 2.11), and the
# first-run wizard's rules: which plugins to copy, plain MP4 detection, script paths, backups, parsers (Task 4.1), and
# wake-to-open's wake.json: the mic endpoint, the lead word, its atomic write and the listener's Run command.
add_library(certifried-bridge-core STATIC)
target_sources(
  certifried-bridge-core
  PRIVATE
    src/audio/mic-rules.cpp
    src/audio/mic-rules.hpp
    src/audio/resampler.cpp
    src/audio/resampler.hpp
    src/audio/sound-rules.cpp
    src/audio/sound-rules.hpp
    src/audio/tones.cpp
    src/audio/tones.hpp
    src/docks/dock-rules.cpp
    src/docks/dock-rules.hpp
    src/docks/page-guard.hpp.in
    src/docks/page-guard.js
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
    src/firstrun/firstrun-rules.cpp
    src/firstrun/firstrun-rules.hpp
    src/firstrun/import-files.cpp
    src/firstrun/import-files.hpp
    src/services/accelerator.cpp
    src/services/accelerator.hpp
    src/services/diagnostics.cpp
    src/services/diagnostics.hpp
    src/services/scrub.cpp
    src/services/scrub.hpp
    src/services/service-rules.cpp
    src/services/service-rules.hpp
    src/services/ws-config.cpp
    src/services/ws-config.hpp
    src/services/zip-writer.cpp
    src/services/zip-writer.hpp
    src/tray/tray-rules.cpp
    src/tray/tray-rules.hpp
    src/updater/detached-start.cpp
    src/updater/detached-start.hpp
    src/updater/quit-words.hpp
    src/updater/releases.cpp
    src/updater/releases.hpp
    src/updater/retire-rules.cpp
    src/updater/retire-rules.hpp
    src/updater/update-store.cpp
    src/updater/update-store.hpp
    src/updater/version.cpp
    src/updater/version.hpp
    src/veyra/veyra-host.cpp
    src/veyra/veyra-host.hpp
    src/veyra/veyra-rules.cpp
    src/veyra/veyra-rules.hpp
    src/wake/wake-config.cpp
    src/wake/wake-config.hpp
    ../../shared/loopback-http.hpp
    ../../shared/wake-names.hpp
)
target_include_directories(certifried-bridge-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
# certifried/shared: path-rules.hpp (Task 3.4), shared with the performance guard.
target_include_directories(certifried-bridge-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../shared")
# The docks' page guard is plain JavaScript (src/docks/page-guard.js, tested in node by tests/page-guard.test.mjs),
# compiled in as text: generated/docks/page-guard.hpp, made again whenever the .js changes.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/docks/page-guard.js" CF_PAGE_GUARD_JS)
if(CF_PAGE_GUARD_JS MATCHES "\\)cfjs\"")
  message(FATAL_ERROR "page-guard.js must not contain the raw string end )cfjs\"")
endif()
configure_file(src/docks/page-guard.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/generated/docks/page-guard.hpp" @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/docks/page-guard.js")
target_include_directories(certifried-bridge-core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(certifried-bridge-core PUBLIC Qt::Core nlohmann_json::nlohmann_json)
# ws-config's password generator (BCryptGenRandom); the diagnostics file (Task 3.4): Studio's secrets opened only to be
# removed (crypt32 DPAPI, bcrypt AES-GCM), the graphics cards (dxgi), the Desktop folder (shell32, ole32).
target_link_libraries(certifried-bridge-core PRIVATE bcrypt crypt32 dxgi shell32 ole32 advapi32)
# Task 5.4: headless Veyra's supervisor (src/veyra/veyra-host.hpp) asks it to quit over its control API
# (certifried/shared/loopback-http.hpp, Winsock).
target_link_libraries(certifried-bridge-core PUBLIC ws2_32)
set_target_properties(certifried-bridge-core PROPERTIES FOLDER certifried)

# The plugin itself.
add_library(certifried-bridge MODULE)
target_sources(
  certifried-bridge
  PRIVATE
    src/audio/mic-tap.cpp
    src/audio/mic-tap.hpp
    src/audio/sound-decoder.cpp
    src/audio/sound-decoder.hpp
    src/audio/sound-fetch.cpp
    src/audio/sound-fetch.hpp
    src/audio/sound-player.cpp
    src/audio/sound-player.hpp
    src/audio/wasapi-out.cpp
    src/audio/wasapi-out.hpp
    src/docks/browser-settle.cpp
    src/docks/browser-settle.hpp
    src/docks/dock-place.cpp
    src/docks/dock-place.hpp
    src/docks/studio-docks.cpp
    src/docks/studio-docks.hpp
    src/engine/host-shell.cpp
    src/engine/host-shell.hpp
    src/engine/supervisor.cpp
    src/engine/supervisor.hpp
    src/firstrun/import-obs.cpp
    src/firstrun/import-studio.cpp
    src/firstrun/pages.hpp
    src/firstrun/recording-page.cpp
    src/firstrun/tier-page.cpp
    src/firstrun/wizard.cpp
    src/firstrun/wizard.hpp
    src/plugin-main.cpp
    src/services/app-use.cpp
    src/services/app-use.hpp
    src/services/clipboard.cpp
    src/services/clipboard.hpp
    src/services/dialogs.cpp
    src/services/dialogs.hpp
    src/services/hotkeys.cpp
    src/services/hotkeys.hpp
    src/services/link-pipe.cpp
    src/services/link-pipe.hpp
    src/services/login-item.cpp
    src/services/login-item.hpp
    src/services/prompt-dialog.cpp
    src/services/prompt-dialog.hpp
    src/services/shortcut.cpp
    src/services/shortcut.hpp
    src/services/win-text.hpp
    src/smoke/smoke-vendor.cpp
    src/smoke/smoke-vendor.hpp
    src/tray/tray-items.cpp
    src/tray/tray-items.hpp
    src/updater/electron-retire.cpp
    src/updater/electron-retire.hpp
    src/updater/updater.cpp
    src/updater/updater.hpp
    src/updater/updates-dialog.cpp
    src/updater/updates-dialog.hpp
    src/wake/wake-switch.cpp
    src/wake/wake-switch.hpp
)
target_compile_definitions(
  certifried-bridge
  PRIVATE CF_UPDATE_REPO="${CF_UPDATE_REPO}" CF_BRIDGE_VERSION="${OBS_VERSION}"
)
# The docks use OBS's own browser panels (obs-browser's QCef, plugins/obs-browser/panel/browser-panel.hpp; its
# QCefWidget signals are moc'd here, as in the frontend). The smoke vendor uses obs-websocket's header-only API.
if(NOT TARGET OBS::browser-panels)
  message(FATAL_ERROR "certifried-bridge needs OBS::browser-panels (ENABLE_BROWSER and ENABLE_BROWSER_PANELS)")
endif()
target_include_directories(certifried-bridge PRIVATE "${CMAKE_SOURCE_DIR}/plugins/obs-websocket/lib")
target_link_libraries(
  certifried-bridge
  PRIVATE
    certifried-bridge-core
    OBS::libobs
    OBS::frontend-api
    OBS::browser-panels
    Qt::Widgets
    Qt::Network
    FFmpeg::avcodec
    FFmpeg::avformat
    FFmpeg::avutil
    FFmpeg::swresample
    avrt
    bcrypt
    advapi32
    dwmapi
    ole32
    powrprof
    shell32
    user32
    winhttp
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
