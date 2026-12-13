cmake_minimum_required(VERSION 3.14)

project(posix-shell-cpp)

option(BUILD_TUI "Build the FTXUI terminal UI (shell_tui)" ON)

file(GLOB HEADER_FILES CONFIGURE_DEPENDS src/*.hpp)

set(CMAKE_CXX_STANDARD 23) # Enable the C++23 standard
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(shell src/main.cpp ${HEADER_FILES})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(shell PRIVATE -Wall -Wextra)
endif()

if(BUILD_TUI AND UNIX)
  find_package(ftxui CONFIG QUIET)
  if(NOT ftxui_FOUND)
    include(FetchContent)
    FetchContent_Declare(
      ftxui
      GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI.git
      GIT_TAG v5.0.0
      GIT_SHALLOW TRUE
    )
    set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(ftxui)
  endif()

  find_library(UTIL_LIB util)
  add_executable(shell_tui tui/main.cpp ${HEADER_FILES})
  target_include_directories(shell_tui PRIVATE src)
  target_link_libraries(shell_tui PRIVATE
    ftxui::screen
    ftxui::dom
    ftxui::component
    $<$<BOOL:${UTIL_LIB}>:${UTIL_LIB}>
  )
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(shell_tui PRIVATE -Wall -Wextra)
  endif()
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
