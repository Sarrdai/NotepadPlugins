cmake_minimum_required(VERSION 3.20)
project(TiffPlusPlus VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
  # Static CRT for every target (the core is linked into the plugin DLL), no runtime dependencies.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/utf-8)
endif()

# ---- platform independent core (TIFF reader, XML, stacks, contrast) + unit tests --------------
add_library(tiff_core STATIC src/core/xml.cpp src/core/tiff.cpp src/core/stack.cpp src/core/imaging.cpp)
if(MSVC)
  target_compile_options(tiff_core PRIVATE /W4)
else()
  target_compile_options(tiff_core PRIVATE -Wall -Wextra)
endif()

if(NOT CMAKE_CROSSCOMPILING)
  enable_testing()
  add_executable(core_tests tests/core_tests.cpp)
  target_link_libraries(core_tests PRIVATE tiff_core)
  add_test(NAME core_tests COMMAND core_tests)
endif()

if(NOT WIN32)
  message(STATUS "Not targeting Windows: only the unit tests are built. "
                 "Build on Windows with Visual Studio (cmake -A x64) to get the plugin.")
  return()
endif()

# ---- plugin DLL: a single file, native Win32 + WIC (no WebView2, no .NET) -----------------------
add_library(TiffPlusPlus SHARED
  src/plugin/plugin.cpp
  src/plugin/stack_controller.cpp
  src/plugin/values_window.cpp
  src/plugin/image_panel.cpp
  src/plugin/image_view.cpp
  src/plugin/win_util.cpp)
set_target_properties(TiffPlusPlus PROPERTIES PREFIX "" OUTPUT_NAME "TiffPlusPlus")
target_compile_definitions(TiffPlusPlus PRIVATE UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(TiffPlusPlus PRIVATE tiff_core
  windowscodecs comctl32 comdlg32 shlwapi shell32 ole32 oleaut32 uuid user32 gdi32)
if(MSVC)
  target_compile_options(TiffPlusPlus PRIVATE /W4)
endif()
