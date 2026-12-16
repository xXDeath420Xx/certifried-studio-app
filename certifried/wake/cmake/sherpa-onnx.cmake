# The wake listener's two build dependencies, from the folder certifried/build/wake-deps.mjs fills:
#   <CF_WAKE_DEPS_DIR>/sherpa-onnx/{include,lib}   the pinned sherpa-onnx library (certifried/wake/sherpa-pin.json)
#   <CF_WAKE_DEPS_DIR>/model/                      the pinned keyword-spotting model
#
# Without CF_WAKE_DEPS_DIR (or when it does not hold those files) nothing here is defined and certifried-wake.exe is not
# built (CF_WAKE_DEPS_FOUND is OFF); certifried-wake-core and its tests build regardless.
#
# What it gives the program target (Task 5):
#   CF_WAKE_DEPS_FOUND        ON when everything below exists
#   cf_sherpa_onnx            IMPORTED (GLOBAL) shared library: link with target_link_libraries(... PRIVATE cf_sherpa_onnx);
#                             it carries the include folder (#include <sherpa-onnx/c-api/c-api.h>) and the import library
#   CF_WAKE_SHERPA_DLLS       the DLLs to put next to certifried-wake.exe (sherpa-onnx-c-api.dll, onnxruntime.dll).
#                             Not onnxruntime_providers_shared.dll: onnxruntime loads it only for a shared execution
#                             provider (CUDA, TensorRT, ...), and the listener uses the CPU one (Task 6b: nothing imports
#                             it, and certifried-wake.exe --file runs without it). wake-deps.mjs still checks its digest.
#   CF_WAKE_MODEL_DIR         the model folder
#   CF_WAKE_MODEL_FILES       the model files the listener loads: encoder, decoder, joiner (int8) and tokens.txt
#   CF_WAKE_BPE_VOCAB         the committed bpe.vocab (certifried/wake/tests/fixtures), which the model archive lacks
#   CF_WAKE_LICENSE_FILES     the committed licence texts (certifried/wake/licenses, ruling R12), shipped in
#                             bin/64bit/wake/wake-licenses (package.mjs checks them against sherpa-pin.json "licenses")

set(CF_WAKE_DEPS_DIR "" CACHE PATH "Folder written by certifried/build/wake-deps.mjs (sherpa-onnx + model); empty = do not build certifried-wake.exe")
set(CF_WAKE_DEPS_FOUND OFF)

if(NOT CF_WAKE_DEPS_DIR)
  message(STATUS "CertiFried wake: CF_WAKE_DEPS_DIR is not set, certifried-wake.exe is not built")
  return()
endif()

get_filename_component(_cf_deps "${CF_WAKE_DEPS_DIR}" ABSOLUTE)
set(_cf_sherpa "${_cf_deps}/sherpa-onnx")
set(_cf_model "${_cf_deps}/model")
set(_cf_sherpa_dlls
  "${_cf_sherpa}/lib/sherpa-onnx-c-api.dll"
  "${_cf_sherpa}/lib/onnxruntime.dll")
set(_cf_model_files
  "${_cf_model}/encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx"
  "${_cf_model}/decoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx"
  "${_cf_model}/joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx"
  "${_cf_model}/tokens.txt")
set(_cf_needed
  "${_cf_sherpa}/include/sherpa-onnx/c-api/c-api.h"
  "${_cf_sherpa}/lib/sherpa-onnx-c-api.lib"
  ${_cf_sherpa_dlls}
  ${_cf_model_files})
set(_cf_missing "")
foreach(_f IN LISTS _cf_needed)
  if(NOT EXISTS "${_f}")
    list(APPEND _cf_missing "${_f}")
  endif()
endforeach()
if(_cf_missing)
  list(JOIN _cf_missing "\n  " _cf_missing_text)
  message(STATUS "CertiFried wake: CF_WAKE_DEPS_DIR (${_cf_deps}) lacks:\n  ${_cf_missing_text}\n  (run node certifried/build/wake-deps.mjs --out <dir>); certifried-wake.exe is not built")
  return()
endif()

add_library(cf_sherpa_onnx SHARED IMPORTED GLOBAL)
set_target_properties(cf_sherpa_onnx PROPERTIES
  IMPORTED_LOCATION "${_cf_sherpa}/lib/sherpa-onnx-c-api.dll"
  IMPORTED_IMPLIB "${_cf_sherpa}/lib/sherpa-onnx-c-api.lib"
  INTERFACE_INCLUDE_DIRECTORIES "${_cf_sherpa}/include")

set(CF_WAKE_SHERPA_DLLS ${_cf_sherpa_dlls})
set(CF_WAKE_MODEL_DIR "${_cf_model}")
set(CF_WAKE_MODEL_FILES ${_cf_model_files})
set(CF_WAKE_BPE_VOCAB "${CMAKE_CURRENT_LIST_DIR}/../tests/fixtures/bpe.vocab")
get_filename_component(CF_WAKE_BPE_VOCAB "${CF_WAKE_BPE_VOCAB}" ABSOLUTE)
file(GLOB CF_WAKE_LICENSE_FILES "${CMAKE_CURRENT_LIST_DIR}/../licenses/*.txt")
set(CF_WAKE_DEPS_FOUND ON)
message(STATUS "CertiFried wake: sherpa-onnx and model found in ${_cf_deps}")
