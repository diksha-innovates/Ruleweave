cmake_minimum_required(VERSION 3.16)
project(ruleweave VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(RULEWEAVE_BUILD_TESTS "Build the unit tests" ON)
option(RULEWEAVE_SANITIZE "Build with AddressSanitizer + UBSan" OFF)

add_compile_options(-Wall -Wextra -Wpedantic)
if(RULEWEAVE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Embed rules/builtin.rules so the binary works without any installed files.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS rules/builtin.rules)
file(READ rules/builtin.rules RULEWEAVE_BUILTIN_RULES)
configure_file(src/builtin.cpp.in builtin.cpp @ONLY)

add_library(ruleweave_core src/lexer.cpp src/rules.cpp src/scanner.cpp
            ${CMAKE_CURRENT_BINARY_DIR}/builtin.cpp)
target_include_directories(ruleweave_core PUBLIC include)

add_executable(ruleweave src/main.cpp)
target_link_libraries(ruleweave PRIVATE ruleweave_core)
target_compile_definitions(ruleweave PRIVATE RULEWEAVE_VERSION="${PROJECT_VERSION}")

if(RULEWEAVE_BUILD_TESTS)
  enable_testing()
  add_executable(ruleweave_tests tests/test_main.cpp)
  target_link_libraries(ruleweave_tests PRIVATE ruleweave_core)
  add_dependencies(ruleweave_tests ruleweave)
  target_compile_definitions(ruleweave_tests PRIVATE RULEWEAVE_EXE="$<TARGET_FILE:ruleweave>"
                             RULEWEAVE_VER="${PROJECT_VERSION}")
  add_test(NAME ruleweave_tests COMMAND ruleweave_tests)
endif()
