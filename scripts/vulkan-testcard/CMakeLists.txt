# Plain Vulkan client. Neither the effect nor its controller is linked here.
add_executable(lumatape_vulkan_testcard main.cpp)
target_compile_features(lumatape_vulkan_testcard PRIVATE cxx_std_17)
target_compile_definitions(lumatape_vulkan_testcard PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
  UNICODE _UNICODE _WIN32_WINNT=0x0A00 VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR)
target_link_libraries(lumatape_vulkan_testcard PRIVATE lt_vk_headers user32 gdi32)
if(MSVC)
  set_property(TARGET lumatape_vulkan_testcard PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(lumatape_vulkan_testcard PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()
