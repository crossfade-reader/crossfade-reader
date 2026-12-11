add_executable(CrossFadeFilesTest CrossFadeFilesTest.cpp)

target_include_directories(CrossFadeFilesTest PRIVATE
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/src
)

target_link_libraries(CrossFadeFilesTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(CrossFadeFilesTest)
