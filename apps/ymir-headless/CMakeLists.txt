add_executable(ymir-headless src/main.cpp src/checkpoint.cpp src/debugger.cpp)
target_link_libraries(ymir-headless PRIVATE ymir::ymir-core)

# Reuse the SDL frontend's versioned core serializer without pulling in its UI dependencies.
find_package(cereal CONFIG QUIET)
if (TARGET cereal::cereal)
    target_link_libraries(ymir-headless PRIVATE cereal::cereal)
else ()
    include(FetchContent)
    FetchContent_Declare(cereal
        URL https://codeload.github.com/USCiLab/cereal/tar.gz/refs/tags/v1.3.2
        URL_HASH SHA256=16a7ad9b31ba5880dac55d62b5d6f243c3ebc8d46a3514149e56b5e7ea81f85f
        SOURCE_SUBDIR header-only)
    FetchContent_MakeAvailable(cereal)
    target_include_directories(ymir-headless SYSTEM PRIVATE "${cereal_SOURCE_DIR}/include")
endif ()

if (Ymir_ENABLE_TESTS)
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
    if (Python3_Interpreter_FOUND)
        add_test(NAME ymir-headless-cli
                 COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/test_headless.py" $<TARGET_FILE:ymir-headless>)
    endif ()
endif ()
