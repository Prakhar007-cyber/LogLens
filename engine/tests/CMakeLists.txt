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
  tokenizer_test.cpp
  posting_list_test.cpp
  inverted_index_test.cpp
)
target_link_libraries(loglens_tests PRIVATE loglens_core loglens_options GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(loglens_tests DISCOVERY_TIMEOUT 60)
