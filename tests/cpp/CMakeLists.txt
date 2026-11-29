add_executable(pyvkgame_tests
  test_version.cpp
  test_vulkan_probe.cpp
  test_swapchain.cpp
  test_color.cpp
  test_memory.cpp
  test_shaders.cpp
  test_scaling.cpp
  test_text.cpp
  test_input.cpp
  test_raytracing.cpp
)
target_link_libraries(pyvkgame_tests PRIVATE pyvkgame_core Catch2::Catch2WithMain)
target_include_directories(pyvkgame_tests PRIVATE ${PVK_GEN_DIR})

include(Catch)
catch_discover_tests(pyvkgame_tests)
