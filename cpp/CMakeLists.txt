# Nebula Launcher — C++20, stage 1 of the rewrite.
#
# What is built here is the layer the rest of the rewrite stands on:
#   nebula_shared    the C module ABI, version compare, hashes, JSON, paths
#   nebula_engine    the host: log, events, tasks, settings, manifest,
#                    integrity, secure module loading, lifecycle
#   Nebula.exe       the bootstrap: verify, load, hand over to Nebula.UI, or say
#                    which component is missing
#   nebula-manifest  writes manifest.json from the modules just built
#   nebula-tests     the CTest suite over the shared layer
#
# The Qt modules (Core, UI, Security, Network, Storage, Minecraft, Auth, Skins)
# are the next stage. Their C ABI and their place in manifest.src.json are
# already fixed here, so adding one is adding a target, not changing a contract.
cmake_minimum_required(VERSION 3.21)

project(NebulaLauncher VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_C_VISIBILITY_PRESET hidden)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /EHsc /utf-8 /Zc:__cplusplus)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wno-unused-parameter)
endif()

option(NEBULA_BUILD_TESTS "Build the CTest suite" ON)
option(NEBULA_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF)
if(NEBULA_WARNINGS_AS_ERRORS)
  if(MSVC)
    add_compile_options(/WX)
  else()
    add_compile_options(-Werror)
  endif()
endif()

add_library(nebula_shared STATIC
  Nebula/shared/text.cpp
  Nebula/shared/hash.cpp
  Nebula/third_party/puff.c
)
target_include_directories(nebula_shared
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/Nebula/shared
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Nebula/third_party
)
target_compile_definitions(nebula_shared PUBLIC NEBULA_CORE_VERSION="1.0.0")

add_library(nebula_engine STATIC Nebula/Engine/engine.cpp)
target_link_libraries(nebula_engine PUBLIC nebula_shared)
target_include_directories(nebula_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/Nebula/Engine)
if(WIN32)
  target_link_libraries(nebula_engine PUBLIC user32 shell32 advapi32)
endif()

add_executable(Nebula WIN32 Nebula/Bootstrap/main.cpp)
target_link_libraries(Nebula PRIVATE nebula_engine)
if(WIN32)
  target_link_libraries(Nebula PRIVATE shell32)
endif()
set_target_properties(Nebula PROPERTIES OUTPUT_NAME "Nebula")

add_executable(nebula-manifest tools/nebula-manifest/main.cpp)
target_link_libraries(nebula-manifest PRIVATE nebula_shared)

if(NEBULA_BUILD_TESTS)
  enable_testing()
  add_executable(nebula-tests Nebula/Tests/tests.cpp)
  target_link_libraries(nebula-tests PRIVATE nebula_shared)
  add_test(NAME nebula-tests COMMAND nebula-tests)
endif()

install(TARGETS Nebula RUNTIME DESTINATION .)
install(TARGETS nebula-manifest RUNTIME DESTINATION tools)
install(FILES Resources/manifest.src.json DESTINATION .)
