add_executable(KeyboardPressQueueTest KeyboardPressQueueTest.cpp)

target_include_directories(KeyboardPressQueueTest PRIVATE
  ${REPO_ROOT}/src
)

target_link_libraries(KeyboardPressQueueTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(KeyboardPressQueueTest)
