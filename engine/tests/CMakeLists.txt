include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(loglens_tests
  codec_test.cpp
  engine_test.cpp
  inverted_index_test.cpp
  posting_list_test.cpp
  query_test.cpp
  segment_test.cpp
  server_test.cpp
  tokenizer_test.cpp
  wal_test.cpp
)
target_link_libraries(loglens_tests PRIVATE loglens_net loglens_options GTest::gtest_main)

include(GoogleTest)
# PRE_TEST: list tests when ctest runs, not at build time, so a sanitizer
# runtime problem shows up as a test failure instead of a broken build.
gtest_discover_tests(loglens_tests DISCOVERY_TIMEOUT 120 DISCOVERY_MODE PRE_TEST)
