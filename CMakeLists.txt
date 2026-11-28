cmake_minimum_required(VERSION 3.24)
project(pyvkgame VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(PYVKGAME_BUILD_PYTHON "Build the nanobind Python extension" OFF)
option(PYVKGAME_BUILD_TESTS "Build the Catch2 C++ tests" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

include(cmake/Dependencies.cmake)

# ---------------------------------------------------------------- core library
add_library(pyvkgame_core STATIC
  src/core/version.cpp
  src/core/vulkan_probe.cpp
  src/core/context.cpp
  src/platform/window.cpp
  src/frame/swapchain.cpp
  src/frame/renderer.cpp
  ${volk_SOURCE_DIR}/volk.c
)
target_include_directories(pyvkgame_core
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/src
          ${volk_SOURCE_DIR}
)
target_link_libraries(pyvkgame_core PUBLIC Vulkan::Headers PRIVATE glfw ${CMAKE_DL_LIBS})
target_compile_definitions(pyvkgame_core
  PUBLIC  VK_NO_PROTOTYPES
          PYVKGAME_VERSION="${PROJECT_VERSION}"
          $<$<CONFIG:Debug>:PYVKGAME_DEBUG=1>
)
if(MSVC)
  target_compile_options(pyvkgame_core PRIVATE /W4 /permissive-)
else()
  target_compile_options(pyvkgame_core PRIVATE -Wall -Wextra -Wpedantic
    $<$<COMPILE_LANGUAGE:C>:-Wno-pedantic>)
endif()

# ---------------------------------------------------------------- python module
if(PYVKGAME_BUILD_PYTHON)
  find_package(Python 3.12 REQUIRED COMPONENTS Interpreter Development.Module
               OPTIONAL_COMPONENTS Development.SABIModule)
  execute_process(
    COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
    OUTPUT_STRIP_TRAILING_WHITESPACE OUTPUT_VARIABLE nanobind_ROOT)
  find_package(nanobind CONFIG REQUIRED)

  nanobind_add_module(_core STABLE_ABI NB_STATIC bindings/module.cpp)
  target_link_libraries(_core PRIVATE pyvkgame_core)
  install(TARGETS _core LIBRARY DESTINATION pyvkgame)
endif()

# ---------------------------------------------------------------- tests
if(PYVKGAME_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/cpp)
endif()
