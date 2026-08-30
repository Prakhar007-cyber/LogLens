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

include(FetchContent)
FetchContent_Declare(
  nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

add_library(loglens_core
  src/codec.cpp
  src/engine.cpp
  src/inverted_index.cpp
  src/io.cpp
  src/log_entry.cpp
  src/query_parser.cpp
  src/search.cpp
  src/segment.cpp
  src/tokenizer.cpp
  src/wal.cpp
)
target_include_directories(loglens_core PUBLIC include)
target_link_libraries(loglens_core PUBLIC Threads::Threads PRIVATE loglens_options)

# Networking (protocol, server, client) is a separate library so the core
# can be embedded and tested without sockets.
add_library(loglens_net
  src/client.cpp
  src/net.cpp
  src/protocol.cpp
  src/server.cpp
)
target_link_libraries(loglens_net PUBLIC loglens_core nlohmann_json::nlohmann_json PRIVATE loglens_options)
if(WIN32)
  target_link_libraries(loglens_net PUBLIC ws2_32)
endif()

add_executable(loglens-engine src/main.cpp)
target_link_libraries(loglens-engine PRIVATE loglens_net loglens_options)

add_executable(loglens-loadgen tools/loadgen.cpp)
target_link_libraries(loglens-loadgen PRIVATE loglens_net loglens_options)

add_executable(loglens-benchtool tools/benchtool.cpp)
target_link_libraries(loglens-benchtool PRIVATE loglens_core loglens_options)

install(TARGETS loglens-engine loglens-loadgen loglens-benchtool RUNTIME DESTINATION bin)

if(LOGLENS_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(LOGLENS_BUILD_BENCH)
  add_subdirectory(bench)
endif()
