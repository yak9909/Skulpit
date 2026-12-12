file(GLOB SKULPIT_CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_library(skulpit-core STATIC ${SKULPIT_CORE_SOURCES})
target_include_directories(skulpit-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# ONNX Runtime はヘッダーだけを使い、DLL は実行時に場所を指定して読む（OnnxRuntime.cpp）
target_include_directories(skulpit-core PRIVATE ${SKULPIT_ORT_INCLUDE})
target_compile_definitions(skulpit-core PRIVATE ORT_API_MANUAL_INIT)
target_link_libraries(skulpit-core PUBLIC signalsmith-stretch)
