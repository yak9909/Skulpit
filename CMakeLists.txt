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
  GIT_TAG master
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Catch2)
FetchContent_GetProperties(dr_libs)
if(NOT dr_libs_POPULATED)
  FetchContent_Populate(dr_libs)
endif()
set(DR_LIBS_DIR ${dr_libs_SOURCE_DIR})

add_subdirectory(core)

enable_testing()
add_subdirectory(tests)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/cli/CMakeLists.txt)
  add_subdirectory(cli)
endif()
