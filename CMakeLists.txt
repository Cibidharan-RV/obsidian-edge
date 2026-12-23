cmake_minimum_required(VERSION 3.24)
project(EdgeShelf LANGUAGES CXX)
if(NOT MSVC OR NOT WIN32)
  message(FATAL_ERROR "EdgeShelf requires MSVC and the Windows SDK")
endif()
add_executable(EdgeShelf WIN32
  src/main.cpp src/core/DropStore.cpp src/core/WindowPairs.cpp
  src/core/ZipArchive.cpp src/core/DisplayMonitors.cpp src/core/AppSettings.cpp
  src/ui/PanelWindow.cpp src/ui/Renderer.cpp
  src/ui/EdgeSensorWindow.cpp src/ui/TrayIcon.cpp src/ole/DropTarget.cpp
  resources/EdgeShelf.rc resources/EdgeShelf.manifest)
target_compile_features(EdgeShelf PRIVATE cxx_std_20)
target_compile_definitions(EdgeShelf PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(EdgeShelf PRIVATE /W4 /permissive- /utf-8)
# MSVC runtime checks and incremental linking are incompatible with ASan.
string(REGEX REPLACE "/RTC[^ ]*" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
target_compile_options(EdgeShelf PRIVATE "$<$<CONFIG:Debug>:/fsanitize=address>")
target_link_options(EdgeShelf PRIVATE "$<$<CONFIG:Debug>:/INCREMENTAL:NO>")
target_link_libraries(EdgeShelf PRIVATE d2d1 dwrite dwmapi shcore shell32 shlwapi oleaut32 ole32 user32 gdi32 windowscodecs uxtheme)
if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM")
  get_filename_component(msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  if(EXISTS "${msvc_bin}/clang_rt.asan_dynamic-x86_64.dll")
    add_custom_command(TARGET EdgeShelf POST_BUILD
      COMMAND "${CMAKE_COMMAND}" "-Dconfig=$<CONFIG>" "-Dbin=${msvc_bin}"
              "-Ddest=$<TARGET_FILE_DIR:EdgeShelf>" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/DebugRuntime.cmake")
  endif()
endif()
