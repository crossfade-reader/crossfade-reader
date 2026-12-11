add_executable(SetupFilesTest SetupFilesTest.cpp ${REPO_ROOT}/lib/Calendar/CalSubscriptions.cpp)

target_include_directories(SetupFilesTest PRIVATE
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib/Calendar
)

target_link_libraries(SetupFilesTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(SetupFilesTest)
