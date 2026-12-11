add_executable(WebLockTest WebLockTest.cpp)

target_include_directories(WebLockTest PRIVATE
  ${REPO_ROOT}/src
)

target_link_libraries(WebLockTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(WebLockTest)
