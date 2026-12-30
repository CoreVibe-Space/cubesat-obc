enable_testing()

add_subdirectory(unit)
add_subdirectory(integration)

# Python-based tooling tests (S1b #94).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(
        NAME provision_tool_test
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/tools/test_provision.py
    )
endif()
