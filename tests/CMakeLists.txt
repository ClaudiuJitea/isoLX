# Tests: cmake -DISOLX_TESTS=ON, then ctest. No test needs root or touches a drive.
find_package(Qt6 6.2 REQUIRED COMPONENTS Test)

function(isolx_test name)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 120 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent;LC_ALL=C.UTF-8")
endfunction()

add_executable(test_core test_core.cpp TestImages.h)
target_link_libraries(test_core PRIVATE isolx-core Qt6::Test)
isolx_test(test_core)

list(TRANSFORM ISOLX_HELPER_SOURCES PREPEND ${CMAKE_SOURCE_DIR}/)
add_executable(test_helper test_helper.cpp TestImages.h ${ISOLX_HELPER_SOURCES})
target_link_libraries(test_helper PRIVATE isolx-core bootrec Qt6::Test)
isolx_test(test_helper)

# The window, with drives that don't exist and a helper that only pretends to write
list(TRANSFORM ISOLX_APP_SOURCES PREPEND ${CMAKE_SOURCE_DIR}/)
add_executable(test_gui test_gui.cpp TestImages.h FakeDevices.h FakeDevices.cpp ${ISOLX_APP_SOURCES})
target_link_libraries(test_gui PRIVATE isolx-core Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::DBus Qt6::Test)
target_compile_definitions(test_gui PRIVATE TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
isolx_test(test_gui)
add_dependencies(test_gui isolx-helper)
