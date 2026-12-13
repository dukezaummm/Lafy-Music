# Windows-only checks for code that needs Windows (Media Foundation, Windows' own tags): built and run by CI.
cmake_minimum_required(VERSION 3.20)
project(lafycr_tests CXX)
add_executable(lafycr_tests mf_test.cpp ../src/mf_audio.cpp ../src/loudness.cpp ../src/tags.cpp ../src/shell_tags.cpp)
target_compile_features(lafycr_tests PRIVATE cxx_std_20)
target_compile_definitions(lafycr_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(lafycr_tests PRIVATE mfplat mfreadwrite mfuuid ole32 propsys shell32)
