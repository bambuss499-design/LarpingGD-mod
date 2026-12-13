cmake_minimum_required(VERSION 3.16)
project(macro_assist_matcher_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(matcher-tests matcher_tests.cpp ../src/MacroMatcher.cpp)
target_include_directories(matcher-tests PRIVATE ../src)

# Compile the real MacroManager input-routing code against small Geode/game
# stubs so timing-assist and mode-toggle behavior can be tested on the host.
add_executable(
    manager-routing-tests
    manager_routing_tests.cpp
    ../src/MacroManager.cpp
    ../src/MacroMatcher.cpp
)
target_include_directories(manager-routing-tests PRIVATE fakes ../src)

enable_testing()
add_executable(toggle-setting-tests toggle_setting_tests.cpp)
target_include_directories(toggle-setting-tests PRIVATE fakes ../src)

add_test(NAME matcher-tests COMMAND matcher-tests)
add_test(NAME manager-routing-tests COMMAND manager-routing-tests)
add_test(NAME toggle-setting-tests COMMAND toggle-setting-tests)
