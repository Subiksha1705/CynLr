cmake_minimum_required(VERSION 3.14)
project(cynlr_pipeline CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(cynlr_pipeline main.cpp)
target_compile_options(cynlr_pipeline PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/O2 /W4>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-O2 -Wall -Wextra>
)

if(UNIX)
    target_link_libraries(cynlr_pipeline pthread)
endif()

if(WIN32)
    target_link_libraries(cynlr_pipeline psapi)
endif()

add_executable(cynlr_tests tests/test_main.cpp)
target_include_directories(cynlr_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_compile_options(cynlr_tests PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/O2 /W4>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-O2 -Wall -Wextra>
)

if(UNIX)
    target_link_libraries(cynlr_tests pthread)
endif()

if(WIN32)
    target_link_libraries(cynlr_tests psapi)
endif()
