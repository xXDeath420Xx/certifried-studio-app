cmake_minimum_required(VERSION 3.28...3.30)

# Unit tests for the bridge's pure logic (certifried-bridge-core). Built only with CF_BUILD_TESTS; nothing here is
# installed. The updater tests are test-<name>.cpp; the studio-engine tests are <name>-test.cpp.

add_custom_target(certifried-bridge-tests)
set_target_properties(certifried-bridge-tests PROPERTIES FOLDER certifried/tests)

# scrub, zip, diagnostics (Task 3.4): the diagnostics file's filter, its zip format, and the whole file on a made-up config folder.
# detached-start (Task 3.5): the installer is started without inheriting the app's handles.
# firstrun-rules (Task 4.1): the first-run wizard's plugin choice, MP4 detection, script paths, backups and parsers;
# firstrun-files: its backup, OBS settings copy, browser profile, plugin copy and close-time plan on folders in %TEMP%.
# retire-rules (Task 4.3): when the app offers to remove Electron Studio, and its uninstall entry's shape.
# veyra-rules (Task 5.4): finding the person's Veyra install, veyra-headless.exe's command line, environment and ready
# line, and when the bridge keeps it running.
# wake-config (wake-to-open): wake.json's mic endpoint and lead word, its shape and atomic write (in %TEMP%), and the
# listener's quoted Run command. The registry switch itself (wake-switch) is not tested here: tests never touch it.
# quit-words (wake-to-open): the updater says "quit" instead of "close" while closing the window only hides it.
set(_cf_tests version releases update-store detached-start frame backoff host-link engine-config shell-rules dock-rules tray-rules accelerator service-rules resampler mic-rules tones sound-rules run-script ws-config app-exclusion scrub zip diagnostics firstrun-rules firstrun-files retire-rules veyra-rules wake-config quit-words)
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

# The server docks' places in the dock layout (Task 2.14): src/docks/dock-place.cpp against a real QMainWindow on Qt's
# "minimal" platform (no screen), with layouts saved the way OBS saves DockState.
add_executable(certifried-test-dock-place dock-place-test.cpp check.hpp ../src/docks/dock-place.cpp)
target_link_libraries(certifried-test-dock-place PRIVATE certifried-bridge-core Qt::Widgets)
set_target_properties(certifried-test-dock-place PROPERTIES FOLDER certifried/tests)
add_dependencies(certifried-bridge-tests certifried-test-dock-place)
add_test(NAME certifried-dock-place COMMAND certifried-test-dock-place)
set_tests_properties(
  certifried-dock-place
  PROPERTIES
    ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt::Core>;QT_QPA_PLATFORM=set:minimal;QT_QPA_PLATFORM_PLUGIN_PATH=set:$<TARGET_FILE_DIR:Qt6::QMinimalIntegrationPlugin>"
)

# What the app's picture is used for (src/services/app-use.cpp): real Qt windows on the "minimal" platform.
add_executable(certifried-test-app-use app-use-test.cpp check.hpp ../src/services/app-use.cpp)
target_link_libraries(certifried-test-app-use PRIVATE certifried-bridge-core Qt::Widgets dwmapi powrprof)
set_target_properties(certifried-test-app-use PROPERTIES FOLDER certifried/tests AUTOMOC ON)
add_dependencies(certifried-bridge-tests certifried-test-app-use)
add_test(NAME certifried-app-use COMMAND certifried-test-app-use)
set_tests_properties(
  certifried-app-use
  PROPERTIES
    ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt::Core>;QT_QPA_PLATFORM=set:minimal;QT_QPA_PLATFORM_PLUGIN_PATH=set:$<TARGET_FILE_DIR:Qt6::QMinimalIntegrationPlugin>"
)

# The sound player and decoder (Task 2.10): their plugin sources with a fake Windows output, real FFmpeg (.deps) and
# WinHTTP, and a loopback page server in the test itself. No libobs and no audio device.
add_executable(
  certifried-test-sound-player
  sound-player-test.cpp
  check.hpp
  ../src/audio/sound-decoder.cpp
  ../src/audio/sound-fetch.cpp
  ../src/audio/sound-player.cpp
  ../src/audio/wasapi-out.cpp
)
target_link_libraries(
  certifried-test-sound-player
  PRIVATE
    certifried-bridge-core
    FFmpeg::avcodec
    FFmpeg::avformat
    FFmpeg::avutil
    FFmpeg::swresample
    avrt
    ole32
    winhttp
    ws2_32
)
set_target_properties(certifried-test-sound-player PROPERTIES FOLDER certifried/tests)
add_dependencies(certifried-bridge-tests certifried-test-sound-player)
add_test(NAME certifried-sound-player COMMAND certifried-test-sound-player)
set_tests_properties(
  certifried-sound-player
  PROPERTIES
    ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:FFmpeg::avcodec>"
)

# The bridge's supervision of headless Veyra (Task 5.4, src/veyra/veyra-host.cpp) with a fake veyra-headless.exe that
# keeps the exe's launch contract (arguments, token on stdin, ready line, a token-checked control server).
add_executable(cf-fake-veyra-headless WIN32 fake-headless.cpp)
target_link_libraries(cf-fake-veyra-headless PRIVATE ws2_32 shell32)
set_target_properties(cf-fake-veyra-headless PROPERTIES FOLDER certifried/tests)
add_executable(certifried-test-veyra-host veyra-host-test.cpp check.hpp)
target_link_libraries(certifried-test-veyra-host PRIVATE certifried-bridge-core)
target_compile_definitions(
  certifried-test-veyra-host
  PRIVATE CF_FAKE_HEADLESS=L"$<TARGET_FILE:cf-fake-veyra-headless>"
)
add_dependencies(certifried-test-veyra-host cf-fake-veyra-headless)
set_target_properties(certifried-test-veyra-host PROPERTIES FOLDER certifried/tests)
add_dependencies(certifried-bridge-tests certifried-test-veyra-host)
add_test(NAME certifried-veyra-host COMMAND certifried-test-veyra-host)
set_tests_properties(
  certifried-veyra-host
  PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt::Core>"
)
