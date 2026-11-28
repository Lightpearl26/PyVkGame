add_executable(pyvkgame_tests
  test_version.cpp
  test_vulkan_probe.cpp
  test_swapchain.cpp
  test_color.cpp
)
target_link_libraries(pyvkgame_tests PRIVATE pyvkgame_core Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(pyvkgame_tests)
