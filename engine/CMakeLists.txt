cmake_minimum_required(VERSION 3.20)
project(loglens_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

option(LOGLENS_BUILD_TESTS "Build unit tests" ON)
option(LOGLENS_BUILD_BENCH "Build microbenchmarks" OFF)
option(LOGLENS_WERROR "Treat warnings as errors" OFF)
# Comma-free list, e.g. -DLOGLENS_SANITIZE="address;undefined" or "thread".
set(LOGLENS_SANITIZE "" CACHE STRING "Sanitizers to enable (address;undefined | thread)")

# Interface target carrying our warning + sanitizer flags so every
# library, test and benchmark gets the same settings.
add_library(loglens_options INTERFACE)
if(MSVC)
  target_compile_options(loglens_options INTERFACE /W4 /permissive-)
  if(LOGLENS_WERROR)
    target_compile_options(loglens_options INTERFACE /WX)
  endif()
else()
  target_compile_options(loglens_options INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual)
  if(LOGLENS_WERROR)
    target_compile_options(loglens_options INTERFACE -Werror)
  endif()
  if(LOGLENS_SANITIZE)
    list(JOIN LOGLENS_SANITIZE "," _san)
    target_compile_options(loglens_options INTERFACE -fsanitize=${_san} -fno-omit-frame-pointer -fno-sanitize-recover=all)
    target_link_options(loglens_options INTERFACE -fsanitize=${_san})
  endif()
endif()

find_package(Threads REQUIRED)

add_library(loglens_core
  src/log_entry.cpp
  src/tokenizer.cpp
  src/inverted_index.cpp
)
target_include_directories(loglens_core PUBLIC include)
target_link_libraries(loglens_core PUBLIC Threads::Threads PRIVATE loglens_options)

if(LOGLENS_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(LOGLENS_BUILD_BENCH)
  add_subdirectory(bench)
endif()
