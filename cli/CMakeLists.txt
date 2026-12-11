add_library(skulpit-cli-lib STATIC CliApp.cpp MidiFile.cpp)
target_include_directories(skulpit-cli-lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${DR_LIBS_DIR})
target_link_libraries(skulpit-cli-lib PUBLIC skulpit-core)

add_executable(skulpit-cli main.cpp)
target_link_libraries(skulpit-cli PRIVATE skulpit-cli-lib)
# 実行に要る onnxruntime.dll とモデルを、実行ファイルの横に置く
add_custom_command(TARGET skulpit-cli POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SKULPIT_ORT_DLL} $<TARGET_FILE_DIR:skulpit-cli>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SKULPIT_MODEL} $<TARGET_FILE_DIR:skulpit-cli>)
