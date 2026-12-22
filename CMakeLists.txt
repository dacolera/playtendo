cmake_minimum_required(VERSION 3.20)
project(playtendo LANGUAGES CXX)

# C++20 obrigatorio (std::span no contrato dos cores). Host: GCC 10+ ou Clang 14+
# (ou Zig: CC="zig cc" CXX="zig c++", que traz Clang e libc++).
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(PLAYTENDO_BUILD_TESTS "Compila os testes de host" ON)
option(PLAYTENDO_BUILD_TOOLS "Compila as ferramentas de desenvolvimento (romhash)" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------- contrato dos cores
add_library(playtendo_core_interface INTERFACE)
target_include_directories(playtendo_core_interface INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ---------------------------------------------------------------- banco de perfis
set(NES_CARTS_INC ${CMAKE_CURRENT_BINARY_DIR}/generated/nes_carts_data.inc)
add_custom_command(
  OUTPUT ${NES_CARTS_INC}
  COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/assets/db/nes_carts.tsv -DOUT=${NES_CARTS_INC}
          -DNAME=kNesCartsTsv -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/assets/db/nes_carts.tsv ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake
  COMMENT "Embutindo assets/db/nes_carts.tsv")
add_library(playtendo_database STATIC
  src/database/hash_scanner.cpp
  src/database/nes_carts.cpp
  ${NES_CARTS_INC}
)
target_include_directories(playtendo_database PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
                           PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

# Correcao de cartuchos de NES pela tabela (depende do banco e do Vega).
add_library(playtendo_nes_fixup STATIC src/database/nes_fixup.cpp)
target_link_libraries(playtendo_nes_fixup PUBLIC playtendo_database playtendo_vega)

# ---------------------------------------------------------------- Vega (NES)
add_library(playtendo_vega STATIC
  src/cores/vega/apu.cpp
  src/cores/vega/cart.cpp
  src/cores/vega/cpu.cpp
  src/cores/vega/mappers.cpp
  src/cores/vega/mappers_extra.cpp
  src/cores/vega/mmc5.cpp
  src/cores/vega/unif.cpp
  src/cores/vega/mappers_more.cpp
  src/cores/vega/fds.cpp
  src/cores/vega/mappers_jy.cpp
  src/cores/vega/mappers_sachen.cpp
  src/cores/vega/palette.cpp
  src/cores/vega/ppu.cpp
  src/cores/vega/vega_core.cpp
)
target_include_directories(playtendo_vega PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(playtendo_vega PUBLIC playtendo_core_interface)

# ---------------------------------------------------------------- Atlas (SNES)
add_library(playtendo_atlas STATIC
  src/cores/atlas/atlas_core.cpp
  src/cores/atlas/cart.cpp
  src/cores/atlas/cpu.cpp
  src/cores/atlas/arm.cpp
  src/cores/atlas/cx4.cpp
  src/cores/atlas/msu1.cpp
  src/cores/atlas/st018.cpp
  src/cores/atlas/sdd1.cpp
  src/cores/atlas/gsu.cpp
  src/cores/atlas/obc1.cpp
  src/cores/atlas/ppu.cpp
  src/cores/atlas/ppu_render.cpp
  src/cores/atlas/sa1.cpp
  src/cores/atlas/smp.cpp
  src/cores/atlas/upd7725.cpp
  src/cores/atlas/dsp.cpp
)
target_include_directories(playtendo_atlas PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(playtendo_atlas PUBLIC playtendo_core_interface)

# ---------------------------------------------------------------- Pandora (N64)
# RDP em Vulkan compute: so os cabecalhos do Vulkan (a libvulkan e carregada
# em tempo de execucao) e o glslangValidator para gerar o SPIR-V, que vai
# embutido no binario. A pasta de cabecalhos e montada no build com so o
# vulkan/ do sistema, para nao trazer o resto de /usr/include.
find_path(PLAYTENDO_VK_HEADER_DIR vulkan/vulkan_core.h REQUIRED)
set(PLAYTENDO_VK_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/vkinc)
file(MAKE_DIRECTORY ${PLAYTENDO_VK_INCLUDE})
file(CREATE_LINK ${PLAYTENDO_VK_HEADER_DIR}/vulkan ${PLAYTENDO_VK_INCLUDE}/vulkan SYMBOLIC)
find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)
set(RDP_SPV ${CMAKE_CURRENT_BINARY_DIR}/generated/rdp.spv)
set(RDP_SPV_INC ${CMAKE_CURRENT_BINARY_DIR}/generated/rdp_spv.inc)
add_custom_command(
  OUTPUT ${RDP_SPV_INC}
  COMMAND ${GLSLANG_VALIDATOR} -V --target-env vulkan1.1 -o ${RDP_SPV} ${CMAKE_CURRENT_SOURCE_DIR}/src/cores/pandora/shaders/rdp.comp
  COMMAND ${CMAKE_COMMAND} -DIN=${RDP_SPV} -DOUT=${RDP_SPV_INC} -DNAME=kRdpSpv -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_spirv.cmake
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/cores/pandora/shaders/rdp.comp ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_spirv.cmake
  COMMENT "Compilando o shader do RDP")
add_library(playtendo_pandora STATIC
  src/cores/pandora/cpu.cpp
  src/cores/pandora/cpu_jit.cpp
  src/cores/pandora/pandora_core.cpp
  src/cores/pandora/rdp.cpp
  src/cores/pandora/rdp_timing.cpp
  src/cores/pandora/rdp_gpu.cpp
  src/cores/pandora/save_db.cpp
  src/cores/pandora/rsp.cpp
  src/cores/pandora/rsp_jit.cpp
  src/jit/exec_memory.cpp
  src/gfx_vulkan/vk_compute.cpp
  ${RDP_SPV_INC}
)
target_include_directories(playtendo_pandora PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
                           PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_include_directories(playtendo_pandora SYSTEM PRIVATE ${PLAYTENDO_VK_INCLUDE})
find_package(Threads REQUIRED)
target_link_libraries(playtendo_pandora PUBLIC playtendo_core_interface Threads::Threads ${CMAKE_DL_LIBS})

# ---------------------------------------------------------------- ferramentas
if(PLAYTENDO_BUILD_TOOLS AND NOT PLAYTENDO_TARGET_PS5)
  add_executable(romhash tools/romhash.cpp)
  target_link_libraries(romhash PRIVATE playtendo_database)

  add_executable(vega_run tools/vega_run.cpp)
  target_include_directories(vega_run PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools)
  target_link_libraries(vega_run PRIVATE playtendo_vega playtendo_database playtendo_nes_fixup)
  add_executable(atlas_run tools/atlas_run.cpp)
  target_include_directories(atlas_run PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools)
  target_link_libraries(atlas_run PRIVATE playtendo_atlas playtendo_database)
  add_executable(pandora_run tools/pandora_run.cpp)
  target_include_directories(pandora_run PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools)
  target_link_libraries(pandora_run PRIVATE playtendo_pandora playtendo_database)
  # Player de desktop com janela, som e controle (SDL2 carregado em tempo de execucao).
  add_executable(pandora_play tools/pandora_play.cpp)
  target_include_directories(pandora_play PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools)
  target_link_libraries(pandora_play PRIVATE playtendo_pandora playtendo_database ${CMAKE_DL_LIBS})
  # O mesmo para NES e SNES (Vega e Atlas).
  add_executable(classic_play tools/classic_play.cpp)
  target_include_directories(classic_play PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools)
  target_link_libraries(classic_play PRIVATE playtendo_vega playtendo_atlas playtendo_database playtendo_nes_fixup ${CMAKE_DL_LIBS})
  # Banco de comparacao com os concorrentes (cores libretro).
  add_executable(retro_host tools/bench/retro_host.cpp)
  target_include_directories(retro_host PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools)
  target_link_libraries(retro_host PRIVATE playtendo_database ${CMAKE_DL_LIBS})
  add_executable(vega_probe tools/vega_probe.cpp)
  target_include_directories(vega_probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(vega_probe PRIVATE playtendo_vega playtendo_database)
endif()

# ---------------------------------------------------------------- testes
if(PLAYTENDO_BUILD_TESTS AND NOT PLAYTENDO_TARGET_PS5)
  enable_testing()
  add_executable(test_hash_scanner tests/test_hash_scanner.cpp)
  target_link_libraries(test_hash_scanner PRIVATE playtendo_database)
  add_test(NAME hash_scanner COMMAND test_hash_scanner)

  add_executable(test_icore_compiles tests/test_icore_compiles.cpp)
  target_link_libraries(test_icore_compiles PRIVATE playtendo_core_interface)
  add_test(NAME icore_compiles COMMAND test_icore_compiles)

  add_executable(test_vega_vrc7 tests/test_vega_vrc7.cpp)
  target_link_libraries(test_vega_vrc7 PRIVATE playtendo_vega)
  add_test(NAME vega_vrc7 COMMAND test_vega_vrc7)
  add_executable(test_vega_fds tests/test_vega_fds.cpp)
  target_link_libraries(test_vega_fds PRIVATE playtendo_vega)
  add_test(NAME vega_fds COMMAND test_vega_fds)
  add_executable(test_atlas_msu1 tests/test_atlas_msu1.cpp)
  target_link_libraries(test_atlas_msu1 PRIVATE playtendo_atlas)
  add_test(NAME atlas_msu1 COMMAND test_atlas_msu1)

  # Testes com ROMs de teste publicas (fora do repositorio): PLAYTENDO_TESTROMS.
  add_executable(test_vega_nestest tests/test_vega_nestest.cpp)
  target_link_libraries(test_vega_nestest PRIVATE playtendo_vega)
  add_test(NAME vega_nestest COMMAND test_vega_nestest)
  set_tests_properties(vega_nestest PROPERTIES SKIP_RETURN_CODE 77)

  add_executable(test_pandora_testroms tests/test_pandora_testroms.cpp)
  find_package(Threads REQUIRED)
  target_link_libraries(test_pandora_testroms PRIVATE playtendo_pandora playtendo_database Threads::Threads)
  target_compile_definitions(test_pandora_testroms PRIVATE
    PANDORA_BASELINE="${CMAKE_CURRENT_SOURCE_DIR}/tests/pandora_testroms_baseline.tsv")
  add_test(NAME pandora_testroms COMMAND test_pandora_testroms)
  add_executable(test_pandora_rsp_vu tests/test_pandora_rsp_vu.cpp)
  target_link_libraries(test_pandora_rsp_vu PRIVATE playtendo_pandora)
  add_test(NAME pandora_rsp_vu COMMAND test_pandora_rsp_vu)
  add_executable(test_pandora_rdp_gpu tests/test_pandora_rdp_gpu.cpp)
  target_link_libraries(test_pandora_rdp_gpu PRIVATE playtendo_pandora)
  add_test(NAME pandora_rdp_gpu COMMAND test_pandora_rdp_gpu)
  set_tests_properties(pandora_rdp_gpu PROPERTIES SKIP_RETURN_CODE 77)
  add_test(NAME pandora_rdp_threads COMMAND test_pandora_rdp_gpu threads)
  add_test(NAME pandora_rdp_gpu_batches COMMAND test_pandora_rdp_gpu lotes)
  set_tests_properties(pandora_rdp_gpu_batches PROPERTIES SKIP_RETURN_CODE 77)
  add_executable(test_pandora_rdp_small_ci tests/test_pandora_rdp_small_ci.cpp)
  target_link_libraries(test_pandora_rdp_small_ci PRIVATE playtendo_pandora)
  add_test(NAME pandora_rdp_small_ci COMMAND test_pandora_rdp_small_ci)
  add_executable(test_pandora_cpu_fpu tests/test_pandora_cpu_fpu.cpp)
  target_link_libraries(test_pandora_cpu_fpu PRIVATE playtendo_pandora)
  add_test(NAME pandora_cpu_fpu COMMAND test_pandora_cpu_fpu)
  add_executable(test_pandora_cpu_mem tests/test_pandora_cpu_mem.cpp)
  target_link_libraries(test_pandora_cpu_mem PRIVATE playtendo_pandora)
  add_test(NAME pandora_cpu_mem COMMAND test_pandora_cpu_mem)
  add_executable(test_pandora_cpu_cop0 tests/test_pandora_cpu_cop0.cpp)
  target_link_libraries(test_pandora_cpu_cop0 PRIVATE playtendo_pandora)
  add_test(NAME pandora_cpu_cop0 COMMAND test_pandora_cpu_cop0)
  set_tests_properties(pandora_testroms PROPERTIES SKIP_RETURN_CODE 77)

  add_executable(test_atlas_cputest tests/test_atlas_cputest.cpp)
  target_link_libraries(test_atlas_cputest PRIVATE playtendo_atlas)
  add_test(NAME atlas_cputest COMMAND test_atlas_cputest)
  set_tests_properties(atlas_cputest PROPERTIES SKIP_RETURN_CODE 77)

  add_executable(test_atlas_st018 tests/test_atlas_st018.cpp)
  target_link_libraries(test_atlas_st018 PRIVATE playtendo_atlas)
  add_test(NAME atlas_st018 COMMAND test_atlas_st018)
  set_tests_properties(atlas_st018 PROPERTIES SKIP_RETURN_CODE 77)
  add_executable(test_atlas_dsp tests/test_atlas_dsp.cpp)
  target_link_libraries(test_atlas_dsp PRIVATE playtendo_atlas)
  add_test(NAME atlas_dsp COMMAND test_atlas_dsp)

  add_executable(test_vega_unif tests/test_vega_unif.cpp)
  target_link_libraries(test_vega_unif PRIVATE playtendo_vega playtendo_database)
  add_test(NAME vega_unif COMMAND test_vega_unif)

  add_executable(test_vega_state tests/test_vega_state.cpp)
  target_link_libraries(test_vega_state PRIVATE playtendo_vega playtendo_database)
  add_test(NAME vega_state COMMAND test_vega_state)

  add_executable(test_vega_memory_map tests/test_vega_memory_map.cpp)
  target_link_libraries(test_vega_memory_map PRIVATE playtendo_vega)
  add_test(NAME vega_memory_map COMMAND test_vega_memory_map)

  add_executable(test_vega_power_cycle tests/test_vega_power_cycle.cpp)
  target_link_libraries(test_vega_power_cycle PRIVATE playtendo_vega)
  add_test(NAME vega_power_cycle COMMAND test_vega_power_cycle)
  set_tests_properties(vega_state PROPERTIES SKIP_RETURN_CODE 77)
endif()
