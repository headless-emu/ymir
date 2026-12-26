add_executable(ymir-headless src/main.cpp)
target_link_libraries(ymir-headless PRIVATE ymir::ymir-core)

if (Ymir_ENABLE_TESTS)
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
    if (Python3_Interpreter_FOUND)
        add_test(NAME ymir-headless-cli
                 COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/test_headless.py" $<TARGET_FILE:ymir-headless>)
    endif ()
endif ()
