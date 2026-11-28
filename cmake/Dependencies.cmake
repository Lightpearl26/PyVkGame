# Third-party dependencies, pinned and fetched at configure time.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# Vulkan headers (provides the Vulkan::Headers target). The loader itself is
# loaded at runtime through volk, so no link-time dependency on libvulkan.
FetchContent_Declare(vulkan_headers
  GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
  GIT_TAG        v1.4.309
  GIT_SHALLOW    TRUE)

# volk: meta-loader. We compile volk.c ourselves, so its CMake project is not
# added (SOURCE_SUBDIR points to a directory that doesn't exist).
FetchContent_Declare(volk
  GIT_REPOSITORY https://github.com/zeux/volk.git
  GIT_TAG        vulkan-sdk-1.4.309.0
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _no_cmake_)

FetchContent_MakeAvailable(vulkan_headers volk)

if(PYVKGAME_BUILD_TESTS)
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.8.1
    GIT_SHALLOW    TRUE)
  FetchContent_MakeAvailable(Catch2)
endif()

# GLFW: window and input. Vulkan is reached through volk (glfwInitVulkanLoader),
# so GLFW never links the Vulkan loader itself.
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw
  GIT_REPOSITORY https://github.com/glfw/glfw.git
  GIT_TAG        3.4
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(glfw)
