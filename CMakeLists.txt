cmake_minimum_required(VERSION 3.13)

project(posix-shell-cpp)

file(GLOB_RECURSE SOURCE_FILES src/*.cpp src/*.hpp)

set(CMAKE_CXX_STANDARD 23) # Enable the C++23 standard
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(shell ${SOURCE_FILES})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(shell PRIVATE -Wall -Wextra)
endif()

enable_testing()

add_executable(header_tests tests/header_tests.cpp)
target_include_directories(header_tests PRIVATE src)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(header_tests PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME HeaderUnitTests COMMAND header_tests)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND AND UNIX)
  add_test(
    NAME ShellIntegrationTests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/shell_integration.py $<TARGET_FILE:shell>
  )
endif()
