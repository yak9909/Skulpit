file(GLOB SKULPIT_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_executable(skulpit-tests ${SKULPIT_TEST_SOURCES})
target_link_libraries(skulpit-tests PRIVATE skulpit-core Catch2::Catch2WithMain)
target_include_directories(skulpit-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${DR_LIBS_DIR})

include(${Catch2_SOURCE_DIR}/extras/Catch.cmake)
catch_discover_tests(skulpit-tests)
