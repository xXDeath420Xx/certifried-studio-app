cmake_minimum_required(VERSION 3.28...3.30)

# CertiFried plugins. Added to the OBS tree by rebrand rule R07
# (add_subdirectory(certifried/plugins) after add_subdirectory(plugins)).

if(NOT OS_WINDOWS)
  message(STATUS "CertiFried plugins: Windows only, skipped on this platform")
  return()
endif()

option(CF_BUILD_TESTS "Build the CertiFried plugin unit tests (CTest; never installed)" ON)

set(CF_UPDATE_REPO "xXDeath420Xx/certifried-studio-app" CACHE STRING "GitHub <owner>/<repo> the updater reads releases from")
if(NOT CF_UPDATE_REPO MATCHES "^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")
  message(FATAL_ERROR "CF_UPDATE_REPO must be <owner>/<repo>, got '${CF_UPDATE_REPO}'")
endif()

if(CF_BUILD_TESTS)
  # Tests are registered under this directory (the wake listener's too, in build_x64/certifried/plugins/wake): run
  # them with
  #   ctest --test-dir build_x64/certifried/plugins -C RelWithDebInfo -R certifried
  enable_testing()
endif()

add_subdirectory(certifried-bridge)
add_subdirectory(performance-guard)
add_subdirectory(veyra-source)
# certifried-wake.exe (wake-to-open), certifried/wake: not an OBS plugin, but built by the same configure, with the
# same CF_BUILD_TESTS switch. Its binary folder is under this one so the ctest above runs its tests.
add_subdirectory(../wake wake)
if(CF_BUILD_TESTS)
  add_subdirectory(frontend-tests)
endif()
