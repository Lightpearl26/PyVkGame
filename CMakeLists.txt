cmake_minimum_required(VERSION 3.24)
project(pyvkgame VERSION 0.4.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(MSVC)
  # Sources are UTF-8 without BOM; MSVC would otherwise read them in the ANSI code page.
  add_compile_options(/utf-8)
endif()

option(PYVKGAME_BUILD_PYTHON "Build the nanobind Python extension" OFF)
option(PYVKGAME_BUILD_TESTS "Build the Catch2 C++ tests" OFF)
# Optional NVIDIA Streamline module (Reflex + DLSS Super Resolution), Windows only. Without the
# SDK the module still compiles as a stub and reports itself unavailable at run time.
option(PYVKGAME_STREAMLINE "Use the NVIDIA Streamline SDK when PYVKGAME_STREAMLINE_SDK is set" ON)
set(PYVKGAME_STREAMLINE_SDK "$ENV{PYVKGAME_STREAMLINE_SDK}" CACHE PATH
    "NVIDIA Streamline SDK folder (holds include/sl.h and bin/x64)")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

include(cmake/Dependencies.cmake)

# ---------------------------------------------------------------- embedded files
# Built-in GLSL is compiled to SPIR-V at build time by the glslang executable we build,
# then embedded (with the include files) as C++ arrays.
set(PVK_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(PVK_EMBED_DIR ${PVK_GEN_DIR}/embedded)
file(MAKE_DIRECTORY ${PVK_EMBED_DIR})
set(PVK_EMBEDDED_HEADERS "")

function(pvk_embed_text input symbol header)
  add_custom_command(
    OUTPUT ${PVK_EMBED_DIR}/${header}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${input} -DOUTPUT=${PVK_EMBED_DIR}/${header}
            -DSYMBOL=${symbol} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake
    DEPENDS ${input} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake
    VERBATIM)
  set(PVK_EMBEDDED_HEADERS ${PVK_EMBEDDED_HEADERS} ${PVK_EMBED_DIR}/${header} PARENT_SCOPE)
endfunction()

file(GLOB PVK_SHADER_INCLUDES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/shaders/include/*.glsl ${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/*.glsl)

function(pvk_embed_shader input symbol header)
  get_filename_component(name ${input} NAME)
  set(spv ${PVK_GEN_DIR}/${name}.spv)
  add_custom_command(
    OUTPUT ${spv}
    COMMAND $<TARGET_FILE:glslang-standalone> -V --target-env vulkan1.3
            -I${CMAKE_CURRENT_SOURCE_DIR}/shaders/include -I${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin
            -o ${spv} ${input}
    DEPENDS ${input} glslang-standalone ${PVK_SHADER_INCLUDES}
    VERBATIM)
  add_custom_command(
    OUTPUT ${PVK_EMBED_DIR}/${header}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${spv} -DOUTPUT=${PVK_EMBED_DIR}/${header}
            -DSYMBOL=${symbol} -DBINARY=1 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake
    DEPENDS ${spv} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake
    VERBATIM)
  set(PVK_EMBEDDED_HEADERS ${PVK_EMBEDDED_HEADERS} ${PVK_EMBED_DIR}/${header} PARENT_SCOPE)
endfunction()

pvk_embed_text(${CMAKE_CURRENT_SOURCE_DIR}/shaders/include/pyvkgame.glsl kPyvkgameGlsl pyvkgame_glsl.hpp)
pvk_embed_text(${CMAKE_CURRENT_SOURCE_DIR}/shaders/include/pyvkgame_rt.glsl kPyvkgameRtGlsl pyvkgame_rt_glsl.hpp)
pvk_embed_shader(${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/fullscreen.vert kFullscreenVertSpirv fullscreen_vert.hpp)
pvk_embed_shader(${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/sprite.vert kSpriteVertSpirv sprite_vert.hpp)
pvk_embed_shader(${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/sprite.frag kSpriteFragSpirv sprite_frag.hpp)
pvk_embed_shader(${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/present.frag kPresentFragSpirv present_frag.hpp)
pvk_embed_shader(${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/upscale.frag kUpscaleFragSpirv upscale_frag.hpp)
pvk_embed_shader(${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/dlss_motion.comp kDlssMotionCompSpirv dlss_motion_comp.hpp)
pvk_embed_shader(${CMAKE_CURRENT_SOURCE_DIR}/shaders/builtin/dlss_motion3d.comp kDlssMotion3dCompSpirv dlss_motion3d_comp.hpp)
add_custom_target(pyvkgame_embedded DEPENDS ${PVK_EMBEDDED_HEADERS})

# ---------------------------------------------------------------- third-party units
# Compiled with warnings off: these are vendored implementation files.
add_library(pyvkgame_thirdparty STATIC
  src/memory/vma.cpp
  src/resources/image_loader.cpp
  ${spirv_reflect_SOURCE_DIR}/spirv_reflect.c
)
target_include_directories(pyvkgame_thirdparty
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${volk_SOURCE_DIR} ${vma_SOURCE_DIR}/include
         ${spirv_reflect_SOURCE_DIR} ${stb_SOURCE_DIR})
target_link_libraries(pyvkgame_thirdparty PUBLIC Vulkan::Headers)
target_compile_definitions(pyvkgame_thirdparty PUBLIC VK_NO_PROTOTYPES)
if(MSVC)
  target_compile_options(pyvkgame_thirdparty PRIVATE /w)
else()
  target_compile_options(pyvkgame_thirdparty PRIVATE -w)
endif()

# ---------------------------------------------------------------- core library
add_library(pyvkgame_core STATIC
  src/core/version.cpp
  src/core/vulkan_probe.cpp
  src/core/context.cpp
  src/platform/window.cpp
  src/platform/input.cpp
  src/memory/deletion_queue.cpp
  src/memory/gpu.cpp
  src/resources/resources.cpp
  src/shader/glslang_compiler.cpp
  src/shader/shader_system.cpp
  src/pipeline/pipeline.cpp
  src/render2d/scaling.cpp
  src/render2d/sprite_batch.cpp
  src/render2d/font.cpp
  src/frame/swapchain.cpp
  src/frame/renderer.cpp
  src/raytracing/ray_tracing.cpp
  src/streamline/streamline.cpp
  ${volk_SOURCE_DIR}/volk.c
)
add_dependencies(pyvkgame_core pyvkgame_embedded)
target_include_directories(pyvkgame_core
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/src
          ${volk_SOURCE_DIR}
  PRIVATE ${PVK_GEN_DIR}
)
target_link_libraries(pyvkgame_core
  PUBLIC  Vulkan::Headers pyvkgame_thirdparty
  PRIVATE glfw glslang::glslang glslang::glslang-default-resource-limits freetype ${CMAKE_DL_LIBS})
target_compile_definitions(pyvkgame_core
  PUBLIC  VK_NO_PROTOTYPES
          PYVKGAME_VERSION="${PROJECT_VERSION}"
          $<$<CONFIG:Debug>:PYVKGAME_DEBUG=1>
)
set(PYVKGAME_HAS_STREAMLINE OFF)
if(WIN32 AND PYVKGAME_STREAMLINE AND PYVKGAME_STREAMLINE_SDK)
  file(TO_CMAKE_PATH "${PYVKGAME_STREAMLINE_SDK}" _pvk_sl_sdk)
  if(EXISTS "${_pvk_sl_sdk}/include/sl.h")
    set(PYVKGAME_HAS_STREAMLINE ON)
    target_include_directories(pyvkgame_core SYSTEM PRIVATE "${_pvk_sl_sdk}/include")
    target_link_libraries(pyvkgame_core PRIVATE version)  # DLL version checks
    target_compile_definitions(pyvkgame_core PRIVATE PYVKGAME_HAS_STREAMLINE=1
      PYVKGAME_STREAMLINE_DEFAULT_DIR="${_pvk_sl_sdk}/bin/x64")
    message(STATUS "PyVkGame: NVIDIA Streamline SDK found in ${_pvk_sl_sdk}")
  else()
    message(WARNING "PyVkGame: no include/sl.h in PYVKGAME_STREAMLINE_SDK=${_pvk_sl_sdk}; "
                    "building without Streamline")
  endif()
endif()
if(NOT PYVKGAME_HAS_STREAMLINE)
  target_compile_definitions(pyvkgame_core PRIVATE PYVKGAME_HAS_STREAMLINE=0)
endif()
if(MSVC)
  target_compile_options(pyvkgame_core PRIVATE /W4 /permissive-)
  target_compile_definitions(pyvkgame_core PRIVATE _CRT_SECURE_NO_WARNINGS)  # std::getenv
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

  nanobind_add_module(_core STABLE_ABI NB_STATIC
    bindings/module.cpp bindings/bind_core.cpp bindings/bind_resources.cpp bindings/bind_renderer.cpp bindings/bind_2d.cpp bindings/bind_input.cpp bindings/bind_effects.cpp bindings/bind_raytracing.cpp
    bindings/bind_streamline.cpp)
  target_link_libraries(_core PRIVATE pyvkgame_core)
  install(TARGETS _core LIBRARY DESTINATION pyvkgame)

  # Type stubs for editors and type checkers, generated from the compiled module.
  nanobind_add_stub(_core_stub
    MODULE _core
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/_core.pyi
    PYTHON_PATH $<TARGET_FILE_DIR:_core>
    DEPENDS _core)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/_core.pyi DESTINATION pyvkgame)
endif()

# ---------------------------------------------------------------- tests
if(PYVKGAME_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/cpp)
endif()
