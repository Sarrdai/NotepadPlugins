cmake_minimum_required(VERSION 3.20)
project(PathTrail VERSION 2.0.0 LANGUAGES CXX)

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

# ---- platform independent core (log, tracker, history, search, hotspots) + unit tests ----------
add_library(trail_core STATIC src/core/text.cpp src/core/trail_core.cpp src/core/panel_model.cpp)
if(MSVC)
  target_compile_options(trail_core PRIVATE /W4)
else()
  target_compile_options(trail_core PRIVATE -Wall -Wextra)
endif()

if(NOT CMAKE_CROSSCOMPILING)
  enable_testing()
  add_executable(core_tests tests/core_tests.cpp)
  target_link_libraries(core_tests PRIVATE trail_core)
  add_test(NAME core_tests COMMAND core_tests)
endif()

if(NOT WIN32)
  message(STATUS "Not targeting Windows: only the unit tests are built. "
                 "Build on Windows with Visual Studio (cmake -A x64) to get the plugin.")
  return()
endif()

# ---- WebView2 SDK (headers + static loader) -----------------------------------------------------
set(WEBVIEW2_VERSION "1.0.2903.40" CACHE STRING "Microsoft.Web.WebView2 NuGet package version")
set(WEBVIEW2_DIR "${CMAKE_BINARY_DIR}/webview2-${WEBVIEW2_VERSION}")
if(NOT EXISTS "${WEBVIEW2_DIR}/build/native/include/WebView2.h")
  set(_nupkg "${CMAKE_BINARY_DIR}/webview2-${WEBVIEW2_VERSION}.zip")
  message(STATUS "Downloading WebView2 SDK ${WEBVIEW2_VERSION}")
  file(DOWNLOAD
    "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${WEBVIEW2_VERSION}/microsoft.web.webview2.${WEBVIEW2_VERSION}.nupkg"
    "${_nupkg}"
    EXPECTED_HASH SHA256=ef128016dd1e51c59178c827ed5b8aa3322c57afa8675d930f8109505542ad74
    STATUS _status)
  list(GET _status 0 _code)
  if(NOT _code EQUAL 0)
    message(FATAL_ERROR "WebView2 SDK download failed: ${_status}")
  endif()
  file(ARCHIVE_EXTRACT INPUT "${_nupkg}" DESTINATION "${WEBVIEW2_DIR}")
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(WEBVIEW2_ARCH x64)
else()
  set(WEBVIEW2_ARCH x86)
endif()

# ---- plugin DLL: a single file (page embedded as resource, WebView2 loader linked statically) ----
enable_language(RC)
set(TRAIL_HTML "${CMAKE_SOURCE_DIR}/src/web/trail.html")
configure_file(src/plugin/PathTrail.rc.in "${CMAKE_BINARY_DIR}/PathTrail.rc" @ONLY)
set_property(SOURCE "${CMAKE_BINARY_DIR}/PathTrail.rc" APPEND PROPERTY OBJECT_DEPENDS "${TRAIL_HTML}")

add_library(PathTrail SHARED
  src/plugin/plugin.cpp
  src/plugin/trail_panel.cpp
  src/plugin/shell_actions.cpp
  "${CMAKE_BINARY_DIR}/PathTrail.rc")
set_target_properties(PathTrail PROPERTIES PREFIX "" OUTPUT_NAME "PathTrail")
target_compile_definitions(PathTrail PRIVATE UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00)
target_include_directories(PathTrail SYSTEM PRIVATE "${WEBVIEW2_DIR}/build/native/include")
target_link_libraries(PathTrail PRIVATE trail_core
  "${WEBVIEW2_DIR}/build/native/${WEBVIEW2_ARCH}/WebView2LoaderStatic.lib" version
  shlwapi ole32 shell32 user32 gdi32 comdlg32 advapi32)
if(MSVC)
  target_compile_options(PathTrail PRIVATE /W4)
endif()
