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

# Vulkan Memory Allocator (header-only; implemented in src/memory/vma.cpp).
FetchContent_Declare(vma
  GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
  GIT_TAG        v3.3.0
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _no_cmake_)

# SPIRV-Reflect: we compile spirv_reflect.c ourselves.
FetchContent_Declare(spirv_reflect
  GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Reflect.git
  GIT_TAG        vulkan-sdk-1.4.309.0
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  _no_cmake_)

# stb_image for PNG/JPEG/BMP/TGA loading (single header, pinned commit).
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
  GIT_TAG        6b5799bae8a1fe3792691ef4b72ae26434c3e799
  SOURCE_SUBDIR  _no_cmake_)

FetchContent_MakeAvailable(vma spirv_reflect stb)

# glslang: runtime GLSL compiler (C interface) and the glslang executable used to
# compile the built-in shaders at build time. No HLSL front end, no optimizer.
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES ON CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glslang
  GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
  GIT_TAG        15.2.0
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(glslang)

# FreeType for text rendering (no zlib/png/bzip2/brotli/harfbuzz).
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(freetype
  GIT_REPOSITORY https://github.com/freetype/freetype.git
  GIT_TAG        VER-2-13-3
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(freetype)
