file(GLOB SKULPIT_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_executable(skulpit-tests ${SKULPIT_TEST_SOURCES})
target_link_libraries(skulpit-tests PRIVATE skulpit-core skulpit-cli-lib Catch2::Catch2WithMain)
target_include_directories(skulpit-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${DR_LIBS_DIR})

target_compile_definitions(skulpit-tests PRIVATE SKULPIT_MODEL_PATH="${SKULPIT_MODEL}")
add_custom_command(TARGET skulpit-tests POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SKULPIT_ORT_DLL} $<TARGET_FILE_DIR:skulpit-tests>)

include(${Catch2_SOURCE_DIR}/extras/Catch.cmake)
catch_discover_tests(skulpit-tests)
