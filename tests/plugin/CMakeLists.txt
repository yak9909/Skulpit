add_executable(skulpit-plugin-tests test_processor.cpp ../AllocGuard.cpp ../TestSignals.cpp)
target_include_directories(skulpit-plugin-tests PRIVATE
  ${CMAKE_SOURCE_DIR}/plugin ${CMAKE_SOURCE_DIR}/tests
  $<TARGET_PROPERTY:Skulpit,INCLUDE_DIRECTORIES>)
target_compile_definitions(skulpit-plugin-tests PRIVATE $<TARGET_PROPERTY:Skulpit,COMPILE_DEFINITIONS>)
target_link_libraries(skulpit-plugin-tests PRIVATE Skulpit skulpit-core Catch2::Catch2WithMain)
add_custom_command(TARGET skulpit-plugin-tests POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SKULPIT_ORT_DLL} $<TARGET_FILE_DIR:skulpit-plugin-tests>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SKULPIT_MODEL} $<TARGET_FILE_DIR:skulpit-plugin-tests>)
catch_discover_tests(skulpit-plugin-tests)
