# A cooperative render-loop test. Never request exclusive mode from CTest.
add_executable(lumatape_d3d11_testcard main.cpp)
target_compile_features(lumatape_d3d11_testcard PRIVATE cxx_std_17)
target_compile_definitions(lumatape_d3d11_testcard PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
  UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_link_libraries(lumatape_d3d11_testcard PRIVATE lumatape_d3d11)
if(MSVC)
  set_property(TARGET lumatape_d3d11_testcard PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(lumatape_d3d11_testcard PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()
add_test(NAME d3d11_windowed_smoke COMMAND lumatape_d3d11_testcard --smoke)
set_tests_properties(d3d11_windowed_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
