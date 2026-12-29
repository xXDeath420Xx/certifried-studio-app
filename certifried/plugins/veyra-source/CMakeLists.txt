cmake_minimum_required(VERSION 3.28...3.30)

# veyra-source (Task 5.4): the "Veyra (enhanced capture)" source. It shows headless Veyra's frames (the Veyra fork's
# veyra-headless.exe, which the bridge starts and supervises) through the fork's shared GPU textures: a named header,
# three named textures and a named fence (fork include/veyra/engine/SharedFrameHeader.h), opened on OBS's own D3D11
# device. It talks to the bridge only through proc handlers on obs_get_proc_handler() (certifried_veyra_ensure,
# certifried_veyra_info; the bridge's src/veyra/veyra-host.hpp; certifried_app_use, its src/services/app-use.hpp) and to
# the performance guard through performance_guard_latest: no plugin links another.

# Pure rules: no libobs, no Direct3D (tests/header-check-test.cpp, tests/control-rules-test.cpp).
add_library(veyra-source-core STATIC)
target_sources(
  veyra-source-core
  PRIVATE
    src/core/capture-arbiter.cpp
    src/core/capture-arbiter.hpp
    src/core/control-rules.cpp
    src/core/control-rules.hpp
    src/core/header-check.cpp
    src/core/header-check.hpp
    src/core/rest-gate.cpp
    src/core/rest-gate.hpp
)
target_include_directories(
  veyra-source-core
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/core" "${CMAKE_CURRENT_SOURCE_DIR}/../../shared"
)
find_package(nlohmann_json 3.11 REQUIRED)
target_link_libraries(veyra-source-core PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(veyra-source-core PUBLIC cxx_std_17)
set_target_properties(veyra-source-core PROPERTIES FOLDER certifried)

# The D3D11 consumer of the shared textures, with no libobs, so tests/frame-reader-test.cpp drives it against a test
# producer on WARP.
add_library(veyra-source-reader STATIC)
target_sources(veyra-source-reader PRIVATE src/frame-reader.cpp src/frame-reader.hpp)
target_include_directories(veyra-source-reader PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(veyra-source-reader PUBLIC veyra-source-core PRIVATE d3d11 d3d12 dxgi)
set_target_properties(veyra-source-reader PROPERTIES FOLDER certifried)

add_library(veyra-source MODULE)
target_sources(
  veyra-source
  PRIVATE
    src/plugin-main.cpp
    src/veyra-control.cpp
    src/veyra-control.hpp
    src/veyra-source.cpp
    src/veyra-source.hpp
    ../../shared/loopback-http.hpp
)
target_include_directories(
  veyra-source
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/plugins/obs-websocket/lib"
)
target_link_libraries(
  veyra-source
  PRIVATE veyra-source-core veyra-source-reader OBS::libobs d3d11 d3d12 dxgi ws2_32
)

configure_file(cmake/windows/obs-module.rc.in veyra-source.rc)
target_sources(veyra-source PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/veyra-source.rc")

set_target_properties(veyra-source PROPERTIES FOLDER certifried PREFIX "")

# Install layout: as certifried-bridge (see its CMakeLists.txt): <app>/obs-plugins/64bit/.
set(CF_VEYRA_SOURCE_DESTINATION "obs-plugins/64bit")

install(TARGETS veyra-source LIBRARY DESTINATION "${CF_VEYRA_SOURCE_DESTINATION}" COMPONENT Runtime)
install(
  FILES "$<TARGET_PDB_FILE:veyra-source>"
  CONFIGURATIONS RelWithDebInfo Debug Release
  DESTINATION "${CF_VEYRA_SOURCE_DESTINATION}"
  COMPONENT Runtime
  OPTIONAL
)

add_custom_command(
  TARGET veyra-source
  POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_VEYRA_SOURCE_DESTINATION}"
  COMMAND
    "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:veyra-source>"
    "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_VEYRA_SOURCE_DESTINATION}"
  COMMAND
    "${CMAKE_COMMAND}" -E $<IF:$<CONFIG:Debug,RelWithDebInfo,Release>,copy_if_different,true>
    "$<TARGET_PDB_FILE:veyra-source>" "${OBS_OUTPUT_DIR}/$<CONFIG>/${CF_VEYRA_SOURCE_DESTINATION}"
  COMMENT "Copy veyra-source to the rundir"
  VERBATIM
)

if(CF_BUILD_TESTS)
  add_subdirectory(tests)
endif()
