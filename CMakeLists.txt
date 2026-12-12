cmake_minimum_required(VERSION 3.25)
project(Skulpit VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /fp:fast)
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
endif()

include(FetchContent)
FetchContent_Declare(Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.7.1
  GIT_SHALLOW TRUE)
FetchContent_Declare(dr_libs
  GIT_REPOSITORY https://github.com/mackron/dr_libs.git
  GIT_TAG dfbebc36e7a17a0f9511798c1bd77d96f0e74413)
FetchContent_Declare(signalsmith-stretch
  GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
  GIT_TAG 1.4.0
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Catch2 signalsmith-stretch)
FetchContent_GetProperties(dr_libs)
if(NOT dr_libs_POPULATED)
  FetchContent_Populate(dr_libs)
endif()
set(DR_LIBS_DIR ${dr_libs_SOURCE_DIR})

# ONNX Runtime（CPU 版、配布済みのバイナリ。MIT）
FetchContent_Declare(onnxruntime
  URL https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-win-x64-1.32.0.zip
  URL_HASH SHA256=aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127)
FetchContent_GetProperties(onnxruntime)
if(NOT onnxruntime_POPULATED)
  FetchContent_Populate(onnxruntime)
endif()
add_library(onnxruntime::onnxruntime SHARED IMPORTED GLOBAL)
set_target_properties(onnxruntime::onnxruntime PROPERTIES
  IMPORTED_LOCATION ${onnxruntime_SOURCE_DIR}/lib/onnxruntime.dll
  IMPORTED_IMPLIB ${onnxruntime_SOURCE_DIR}/lib/onnxruntime.lib
  INTERFACE_INCLUDE_DIRECTORIES ${onnxruntime_SOURCE_DIR}/include)
set(SKULPIT_ORT_DLL ${onnxruntime_SOURCE_DIR}/lib/onnxruntime.dll)
set(SKULPIT_MODEL ${CMAKE_CURRENT_SOURCE_DIR}/models/swift_f0.onnx)

add_subdirectory(core)

enable_testing()
add_subdirectory(tests)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/cli/CMakeLists.txt)
  add_subdirectory(cli)
endif()

option(SKULPIT_BUILD_PLUGIN "VST3 プラグインもビルドする（JUCE を取ってくる）" ON)
if(SKULPIT_BUILD_PLUGIN)
  add_subdirectory(plugin)
endif()
