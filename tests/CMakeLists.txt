cmake_minimum_required(VERSION 3.16)
project(macro_assist_matcher_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(matcher-tests matcher_tests.cpp ../src/MacroMatcher.cpp)
target_include_directories(matcher-tests PRIVATE ../src)

enable_testing()
add_test(NAME matcher-tests COMMAND matcher-tests)
