# Toolchain do PS5 (payload / homebrew). PLACEHOLDER: ainda nao validado.
#
# Pendente de decisao: qual SDK de homebrew sera usado e qual target triple ele
# exige. A spec cita "x86_64-scei-ps5"; isso precisa ser confirmado contra o SDK
# escolhido antes de qualquer build real. Nada aqui foi testado em hardware.
#
# Uso previsto:
#   cmake -S . -B build-ps5 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ps5.cmake \
#         -DPS5_SDK_ROOT=/caminho/do/sdk

set(PLAYTENDO_TARGET_PS5 ON CACHE BOOL "Build para PS5" FORCE)
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT DEFINED PS5_SDK_ROOT)
  if(DEFINED ENV{PS5_SDK_ROOT})
    set(PS5_SDK_ROOT $ENV{PS5_SDK_ROOT})
  else()
    message(FATAL_ERROR "Defina PS5_SDK_ROOT (variavel CMake ou de ambiente).")
  endif()
endif()

set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
# TODO: --target, --sysroot, flags de link e formato de saida conforme o SDK.

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
