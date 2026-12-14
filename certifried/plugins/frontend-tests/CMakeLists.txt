cmake_minimum_required(VERSION 3.28...3.30)

# Tests of upstream frontend files as the app compiles them (the rebrand rules applied first, as in CI). Built only with
# CF_BUILD_TESTS; nothing here is installed.
#
# source-label (Task 5.4b, rules S01-S07): frontend/components/OBSSourceLabel.cpp against this tree's libobs (no video,
# no audio) and Qt's "minimal" platform. Its libobs callbacks never touch the label off the UI thread, a hand-off for a
# deleted label is dropped, the label can be deleted while its source's "destroy" signal runs (the exit race, forced),
# and no connection is left behind whichever side finishes first.

add_executable(
  certifried-test-source-label
  source-label-test.cpp
  ../certifried-bridge/tests/check.hpp
  "${CMAKE_SOURCE_DIR}/frontend/components/OBSSourceLabel.cpp"
  "${CMAKE_SOURCE_DIR}/frontend/components/OBSSourceLabel.hpp"
)
target_include_directories(
  certifried-test-source-label
  PRIVATE "${CMAKE_SOURCE_DIR}/frontend" "${CMAKE_CURRENT_SOURCE_DIR}/../certifried-bridge/tests"
)
target_link_libraries(certifried-test-source-label PRIVATE OBS::libobs Qt::Widgets)
set_target_properties(certifried-test-source-label PROPERTIES AUTOMOC ON FOLDER certifried/tests)

add_test(NAME certifried-source-label COMMAND certifried-test-source-label)
# obs.dll, w32-pthreads.dll, FFmpeg (libobs' media-io) and Qt come from the build and obs-deps folders: on PATH for
# this test only.
set_tests_properties(
  certifried-source-label
  PROPERTIES
    TIMEOUT 120
    ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:OBS::libobs>;PATH=path_list_prepend:$<TARGET_FILE_DIR:OBS::w32-pthreads>;PATH=path_list_prepend:$<TARGET_FILE_DIR:FFmpeg::avcodec>;QT_QPA_PLATFORM=set:minimal;QT_QPA_PLATFORM_PLUGIN_PATH=set:$<TARGET_FILE_DIR:Qt6::QMinimalIntegrationPlugin>"
)
