cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(api_testcard LANGUAGES CXX)
endif()

# Plain Win32 client. No LumaTape SDK, graphics layers or game dependencies.
add_executable(lumatape_api_testcard main.cpp)
target_compile_features(lumatape_api_testcard PRIVATE cxx_std_17)
target_compile_definitions(lumatape_api_testcard PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
  UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_link_libraries(lumatape_api_testcard PRIVATE d3d9 d3d11 d3d12 dxgi opengl32 user32 gdi32)
if(MSVC)
  set_property(TARGET lumatape_api_testcard PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(lumatape_api_testcard PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()
