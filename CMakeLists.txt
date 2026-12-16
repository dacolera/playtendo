cmake_minimum_required(VERSION 3.20)
project(ps5_retro_engine LANGUAGES CXX)

# C++20 obrigatorio (std::span no contrato dos cores). Host: GCC 10+ ou Clang 14+.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RETRO_BUILD_TESTS "Compila os testes de host" ON)
option(RETRO_BUILD_TOOLS "Compila as ferramentas de desenvolvimento (romhash)" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------- contrato dos cores
add_library(retro_core_interface INTERFACE)
target_include_directories(retro_core_interface INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ---------------------------------------------------------------- banco de perfis
add_library(retro_database STATIC
  src/database/hash_scanner.cpp
)
target_include_directories(retro_database PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ---------------------------------------------------------------- ferramentas
if(RETRO_BUILD_TOOLS AND NOT RETRO_TARGET_PS5)
  add_executable(romhash tools/romhash.cpp)
  target_link_libraries(romhash PRIVATE retro_database)
endif()

# ---------------------------------------------------------------- testes
if(RETRO_BUILD_TESTS AND NOT RETRO_TARGET_PS5)
  enable_testing()
  add_executable(test_hash_scanner tests/test_hash_scanner.cpp)
  target_link_libraries(test_hash_scanner PRIVATE retro_database)
  add_test(NAME hash_scanner COMMAND test_hash_scanner)
endif()
