cmake_minimum_required(VERSION 3.28...3.30)

# certifried-wake.exe, the wake listener (wake-to-open design A, certifried/docs/specs/2026-12-16-wake-to-open-design.md).
# Added from certifried/plugins/CMakeLists.txt (add_subdirectory(../wake wake)), so it is configured in the same build
# as the plugins and its tests run in the same ctest tree (build_x64/certifried/plugins/wake). Windows only.
#
# Task 4: the pure core (certifried-wake-core): the keywords and their word pieces, wake.json, when to listen, and the
# hit/launch state. It has no sherpa-onnx and no Win32, so its unit tests build and run on their own.

add_library(certifried-wake-core STATIC)
# Task 5 adds the program's pure parts here, so they are tested the same way: capture-rules (which mic to open after a
# failure, and when) and listener-rules (command line, tray words, --file output, keywords vs. the model's tokens).
target_sources(
  certifried-wake-core
  PRIVATE
    src/wake-core.cpp
    src/wake-core.hpp
    src/capture-rules.cpp
    src/capture-rules.hpp
    src/listener-rules.cpp
    src/listener-rules.hpp
    ../shared/wake-names.hpp
)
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

# Task 5: certifried-wake.exe (WIN32: no console; --file / --dry-run use the console they were started from). Only
# with the dependencies (CF_WAKE_DEPS_FOUND). Next to it in the build folder: sherpa-onnx's DLLs and wake-model\ (the
# int8 model files, tokens.txt and the committed bpe.vocab), the layout Task 6b installs into bin\64bit\wake, so the
# built exe runs as it is (certifried-wake.exe --file <wav>).
if(CF_WAKE_DEPS_FOUND)
  add_executable(certifried-wake WIN32)
  target_sources(
    certifried-wake
    PRIVATE
      src/main.cpp
      src/capture.cpp
      src/capture.hpp
      src/spotter.cpp
      src/spotter.hpp
      src/tray.cpp
      src/tray.hpp
      src/wake-log.cpp
      src/wake-log.hpp
      src/wake.rc
      ../shared/app-exclusion.hpp
      ../shared/wake-names.hpp
  )
  target_link_libraries(certifried-wake PRIVATE certifried-wake-core cf_sherpa_onnx ole32 shell32 user32 advapi32 userenv)
  target_compile_definitions(certifried-wake PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  set_target_properties(certifried-wake PROPERTIES FOLDER certifried)
  add_custom_command(
    TARGET certifried-wake
    POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${CF_WAKE_SHERPA_DLLS} "$<TARGET_FILE_DIR:certifried-wake>"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:certifried-wake>/wake-model"
    COMMAND
      "${CMAKE_COMMAND}" -E copy_if_different ${CF_WAKE_MODEL_FILES} "${CF_WAKE_BPE_VOCAB}"
      "$<TARGET_FILE_DIR:certifried-wake>/wake-model"
    COMMENT "certifried-wake: sherpa-onnx DLLs and wake-model next to the exe"
    VERBATIM
  )

  # Task 6b: the same layout in the install tree (cmake --install), where certifried/build/package.mjs takes it from,
  # in the listener's own folder bin/64bit/wake (ruling R17: none of its DLLs next to certifried-studio.exe; the
  # listener opens ..\certifried-studio.exe, shared/wake-names.hpp kListenerInApp): certifried-wake.exe (+ .pdb, which
  # the installer leaves out), the two DLLs, wake-model/ with exactly the int8 model files, tokens.txt and the committed
  # bpe.vocab, and wake-licenses/ with the licence texts of sherpa-onnx and onnxruntime (ruling R12). package.mjs checks
  # each against certifried/wake/sherpa-pin.json and refuses anything else in that folder (certifried/build/ours.json
  # adds it).
  set(_cf_wake_destination "${OBS_EXECUTABLE_DESTINATION}/wake")
  install(TARGETS certifried-wake RUNTIME DESTINATION "${_cf_wake_destination}" COMPONENT Runtime)
  install(
    FILES "$<TARGET_PDB_FILE:certifried-wake>"
    CONFIGURATIONS RelWithDebInfo Debug Release
    DESTINATION "${_cf_wake_destination}"
    COMPONENT Runtime
    OPTIONAL
  )
  install(FILES ${CF_WAKE_SHERPA_DLLS} DESTINATION "${_cf_wake_destination}" COMPONENT Runtime)
  install(
    FILES ${CF_WAKE_MODEL_FILES} "${CF_WAKE_BPE_VOCAB}"
    DESTINATION "${_cf_wake_destination}/wake-model"
    COMPONENT Runtime
  )
  install(FILES ${CF_WAKE_LICENSE_FILES} DESTINATION "${_cf_wake_destination}/wake-licenses" COMPONENT Runtime)
endif()

if(CF_BUILD_TESTS)
  add_subdirectory(tests)
endif()
