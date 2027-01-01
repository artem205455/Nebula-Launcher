# Nebula Launcher — C++20. One executable, real modules, one C ABI.
#
#   Nebula.exe          the bootstrap: verify, load, hand over, or say why not
#   Nebula.Security.dll the first real module: digests, Ed25519, DPAPI, paths
#   nebula-manifest     writes manifest.json from the modules just built
#   nebula-tests        CTest over the shared layer
#
# The shared code is statically linked into the executable and into every
# module, so the launcher has no runtime of its own to ship and no module can
# be broken by another module's runtime. What crosses a DLL boundary is the C
# ABI in Nebula/shared/abi.h, and nothing else.
#
# The remaining modules (Core, UI, Network, Storage, Minecraft, Auth, Skins)
# are added the same way: one target, one source, one entry in manifest.src.json.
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
  # -Wpedantic stays on. The one compiler extension the launcher needs
  # (128-bit arithmetic for Ed25519) is marked __extension__ where it is used,
  # so an accidental second extension still fails the build.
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

# ---------------------------------------------------------------------------
# Shared: the ABI, version compare, hashes, JSON, paths, and the inflate.
# Linked statically into the executable and into every module.
# ---------------------------------------------------------------------------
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

# ---------------------------------------------------------------------------
# Engine: the host. Linked into Nebula.exe, because the manifest and digest
# checks have to work before any module exists.
# ---------------------------------------------------------------------------
add_library(nebula_engine STATIC Nebula/Engine/engine.cpp)
target_link_libraries(nebula_engine PUBLIC nebula_shared)
target_include_directories(nebula_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/Nebula/Engine)
if(WIN32)
  target_link_libraries(nebula_engine PUBLIC user32 shell32 advapi32)
endif()

# ---------------------------------------------------------------------------
# The Windows icon: the product's SVG logo, rasterised and written as
# an ICO with every frame Windows asks for. It is built for the host on the
# runner (the cross compiler cannot run there), then given to the Windows
# resource compiler for both executables. One source, one icon, no redrawing.
# ---------------------------------------------------------------------------
add_executable(nebula-icon tools/nebula-icon/main.cpp Nebula/third_party/puff.c)
target_include_directories(nebula-icon PRIVATE Nebula/third_party)
add_executable(nebula-ico-check tools/nebula-icon/check.cpp)

# ---------------------------------------------------------------------------
# Nebula.exe
# ---------------------------------------------------------------------------
add_executable(Nebula WIN32 Nebula/Bootstrap/main.cpp)
target_link_libraries(Nebula PRIVATE nebula_engine)
if(WIN32)
  target_link_libraries(Nebula PRIVATE shell32)
  if(NOT MSVC)
    # wWinMain, not WinMain: mingw needs -municode for the wide entry point.
    target_link_options(Nebula PRIVATE -municode)
  endif()
  # An ICO resource is what Explorer, the EXE's Properties page and the taskbar
  # read. A window icon alone changes none of those. CI prepares the ICO with
  # the host copy of nebula-icon and names it here, because the cross compiler
  # cannot run its own output. A native Windows build without the cache entry
  # generates it as part of the build.
  set(NEBULA_ICON_PATH "" CACHE FILEPATH "ICO embedded in both Windows executables")
  if(NOT NEBULA_ICON_PATH)
    add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/nebula-app.ico
      COMMAND $<TARGET_FILE:nebula-icon>
              --src ${CMAKE_CURRENT_SOURCE_DIR}/design/logo.svg
              --out ${CMAKE_BINARY_DIR}/nebula-app.ico
      DEPENDS nebula-icon ${CMAKE_CURRENT_SOURCE_DIR}/design/logo.svg
      COMMENT "Preparing the Windows icon from the Nebula logo")
    add_custom_target(nebula_ico DEPENDS ${CMAKE_BINARY_DIR}/nebula-app.ico)
    set(NEBULA_ICON_PATH "${CMAKE_BINARY_DIR}/nebula-app.ico")
  elseif(NOT EXISTS "${NEBULA_ICON_PATH}")
    message(FATAL_ERROR "NEBULA_ICON_PATH names no file: ${NEBULA_ICON_PATH}")
  endif()
  # One resource script for both executables. The icon path is filled at
  # configure time; generating the ICO is a dependency of both targets.
  if(WIN32 AND MSVC)
    file(TO_NATIVE_PATH "${NEBULA_ICON_PATH}" NEBULA_ICON_PATH)
  endif()
  configure_file(${CMAKE_CURRENT_SOURCE_DIR}/Resources/app.rc.in
                 ${CMAKE_BINARY_DIR}/app.rc @ONLY)
  if(TARGET nebula_ico)
    add_dependencies(Nebula nebula_ico)
  endif()
  target_sources(Nebula PRIVATE ${CMAKE_BINARY_DIR}/app.rc)
endif()
set_target_properties(Nebula PROPERTIES OUTPUT_NAME "Nebula")

# ---------------------------------------------------------------------------
# Nebula.Security.dll
# ---------------------------------------------------------------------------
add_library(Nebula.Security SHARED Nebula/Modules/Security/security.cpp)
target_link_libraries(Nebula.Security PRIVATE nebula_shared)
set_target_properties(Nebula.Security PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.Security"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  target_link_libraries(Nebula.Security PRIVATE crypt32)
  # No import library is handed out: the module is reached by GetProcAddress.
  set_target_properties(Nebula.Security PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  # The loader asks for the same file name on every platform, so the manifest
  # is one document. On Linux the copy is an ELF that dlopen() reads happily.
  add_custom_command(TARGET Nebula.Security POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.Security>
            ${CMAKE_BINARY_DIR}/Nebula.Security.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# Nebula.Network.dll — HTTPS, resumed downloads, ZIP, Server List Ping
# ---------------------------------------------------------------------------
add_library(Nebula.Network SHARED Nebula/Modules/Network/network.cpp)
target_link_libraries(Nebula.Network PRIVATE nebula_shared)
target_include_directories(Nebula.Network PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Nebula/third_party)
set_target_properties(Nebula.Network PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.Network"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  target_link_libraries(Nebula.Network PRIVATE winhttp ws2_32)
  set_target_properties(Nebula.Network PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  add_custom_command(TARGET Nebula.Network POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.Network>
            ${CMAKE_BINARY_DIR}/Nebula.Network.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# Nebula.Storage.dll — launcher.json, records, servers, atomic writes, the cache
# ---------------------------------------------------------------------------
add_library(Nebula.Storage SHARED Nebula/Modules/Storage/storage.cpp)
target_link_libraries(Nebula.Storage PRIVATE nebula_shared)
set_target_properties(Nebula.Storage PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.Storage"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  set_target_properties(Nebula.Storage PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  add_custom_command(TARGET Nebula.Storage POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.Storage>
            ${CMAKE_BINARY_DIR}/Nebula.Storage.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# Nebula.Minecraft.dll — Java, Maven coordinates, the Forge profile, the launch
# command line, the installed client jar
# ---------------------------------------------------------------------------
add_library(Nebula.Minecraft SHARED Nebula/Modules/Minecraft/minecraft.cpp)
target_link_libraries(Nebula.Minecraft PRIVATE nebula_shared)
set_target_properties(Nebula.Minecraft PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.Minecraft"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  set_target_properties(Nebula.Minecraft PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  add_custom_command(TARGET Nebula.Minecraft POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.Minecraft>
            ${CMAKE_BINARY_DIR}/Nebula.Minecraft.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# Nebula.Auth.dll — Microsoft sign-in, Xbox Live, XSTS, Minecraft, the profile
# ---------------------------------------------------------------------------
add_library(Nebula.Auth SHARED Nebula/Modules/Auth/auth.cpp)
target_link_libraries(Nebula.Auth PRIVATE nebula_shared)
set_target_properties(Nebula.Auth PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.Auth"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  # bcrypt for the verifier's random bytes, ws2_32 for the loopback listener
  # the browser answers on.
  target_link_libraries(Nebula.Auth PRIVATE bcrypt ws2_32)
  set_target_properties(Nebula.Auth PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  add_custom_command(TARGET Nebula.Auth POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.Auth>
            ${CMAKE_BINARY_DIR}/Nebula.Auth.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# Nebula.Skins.dll — the Nebula Skins API: link, profile, skins, capes, the
# document the mod reads
# ---------------------------------------------------------------------------
add_library(Nebula.Skins SHARED Nebula/Modules/Skins/skins.cpp)
target_link_libraries(Nebula.Skins PRIVATE nebula_shared)
set_target_properties(Nebula.Skins PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.Skins"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  set_target_properties(Nebula.Skins PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  add_custom_command(TARGET Nebula.Skins POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.Skins>
            ${CMAKE_BINARY_DIR}/Nebula.Skins.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# Nebula.Core.dll — the coordinator: state, settings, the five-step runner
# ---------------------------------------------------------------------------
add_library(Nebula.Core SHARED Nebula/Modules/Core/core.cpp)
target_link_libraries(Nebula.Core PRIVATE nebula_shared)
set_target_properties(Nebula.Core PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.Core"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  set_target_properties(Nebula.Core PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  add_custom_command(TARGET Nebula.Core POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.Core>
            ${CMAKE_BINARY_DIR}/Nebula.Core.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# Nebula.UI.dll — the window, on Qt 6 Widgets
# ---------------------------------------------------------------------------
# The Windows build links the Qt 6 tree `aqtinstall` writes, by naming its
# headers and its import libraries rather than by asking Qt's CMake package for
# them: that package wants a host Qt whenever the target is not the host, while
# the tree itself is complete. Nothing about the build is relaxed — the
# compiler options are the ones every other module gets — and a build that was
# told to use Qt but was handed no tree stops here instead of producing a
# module that opens nothing.
option(NEBULA_WITH_QT "Build Nebula.UI against Qt 6 for Windows" OFF)
if(NEBULA_WITH_QT)
  set(NEBULA_QT_ROOT "$ENV{CROSS_QT}" CACHE PATH "Qt 6 tree for the target")
  if(NOT EXISTS "${NEBULA_QT_ROOT}/include/QtWidgets/QApplication")
    message(FATAL_ERROR
      "NEBULA_WITH_QT is on and NEBULA_QT_ROOT (or CROSS_QT) does not name a Qt 6 tree")
  endif()
  add_library(Nebula.UI SHARED Nebula/Modules/UI/ui.cpp)
  if(WIN32)
    set(home_cover "${CMAKE_CURRENT_SOURCE_DIR}/Resources/home-cover.png")
    configure_file(Resources/home-cover.rc.in home-cover.rc @ONLY)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/home-cover.rc"
      PROPERTIES OBJECT_DEPENDS "${home_cover}")
    target_sources(Nebula.UI PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/home-cover.rc")
  endif()
  # The import libraries are named the way a mingw Qt build names them, which
  # is either `libQt6X.a` or `libQt6X.dll.a`: both are looked for, and a tree
  # that carries neither is a configuration error rather than a link that
  # half-works.
  set(NEBULA_QT_LIBS "")
  foreach(module Qt6Widgets Qt6Gui Qt6Network Qt6Core)
    set(chosen "")
    foreach(candidate
            "${NEBULA_QT_ROOT}/lib/lib${module}.a"
            "${NEBULA_QT_ROOT}/lib/lib${module}.dll.a")
      if(EXISTS "${candidate}")
        set(chosen "${candidate}")
      endif()
    endforeach()
    if(NOT chosen)
      message(FATAL_ERROR "the Qt 6 tree carries no import library for ${module}")
    endif()
    list(APPEND NEBULA_QT_LIBS "${chosen}")
  endforeach()
  target_link_libraries(Nebula.UI PRIVATE nebula_shared ${NEBULA_QT_LIBS})
  # Qt is a third-party header tree: it is included as SYSTEM so that a warning
  # inside Qt's own headers is not this project's build failure, while every
  # warning in this project's code stays an error. Nothing about our own
  # options changes.
  target_include_directories(Nebula.UI SYSTEM PRIVATE
    "${NEBULA_QT_ROOT}/include"
    "${NEBULA_QT_ROOT}/include/QtCore"
    "${NEBULA_QT_ROOT}/include/QtGui"
    "${NEBULA_QT_ROOT}/include/QtWidgets"
    "${NEBULA_QT_ROOT}/include/QtNetwork"
    "${NEBULA_QT_ROOT}/mkspecs/win32-g++")
  target_compile_definitions(Nebula.UI PRIVATE
    UNICODE _UNICODE QT_CORE_LIB QT_GUI_LIB QT_WIDGETS_LIB QT_NETWORK_LIB)
else()
  # A build with no Qt still carries the module, and it refuses to open a
  # window rather than pretending to: the manifest names one file on every build.
  add_library(Nebula.UI SHARED Nebula/Modules/UI/ui_stub.cpp)
  target_link_libraries(Nebula.UI PRIVATE nebula_shared)
endif()
set_target_properties(Nebula.UI PROPERTIES
  PREFIX ""
  OUTPUT_NAME "Nebula.UI"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
  set_target_properties(Nebula.UI PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
else()
  add_custom_command(TARGET Nebula.UI POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Nebula.UI>
            ${CMAKE_BINARY_DIR}/Nebula.UI.dll
    COMMENT "Naming the module as the manifest does"
  )
endif()

# ---------------------------------------------------------------------------
# NebulaUpdater.exe — the replacement a running launcher cannot do to itself
# ---------------------------------------------------------------------------
add_executable(NebulaUpdater Nebula/Updater/main.cpp)
target_link_libraries(NebulaUpdater PRIVATE nebula_shared)
if(NEBULA_WITH_QT)
  target_link_libraries(NebulaUpdater PRIVATE ${NEBULA_QT_LIBS})
  target_include_directories(NebulaUpdater SYSTEM PRIVATE
    "${NEBULA_QT_ROOT}/include"
    "${NEBULA_QT_ROOT}/include/QtCore"
    "${NEBULA_QT_ROOT}/include/QtGui"
    "${NEBULA_QT_ROOT}/include/QtWidgets"
    "${NEBULA_QT_ROOT}/include/QtNetwork"
    "${NEBULA_QT_ROOT}/mkspecs/win32-g++")
  target_compile_definitions(NebulaUpdater PRIVATE
    UNICODE _UNICODE QT_CORE_LIB QT_GUI_LIB QT_WIDGETS_LIB QT_NETWORK_LIB
    NEBULA_UPDATER_WITH_QT)
  set_target_properties(NebulaUpdater PROPERTIES WIN32_EXECUTABLE TRUE)
endif()
set_target_properties(NebulaUpdater PROPERTIES OUTPUT_NAME "NebulaUpdater")
if(WIN32)
  if(TARGET nebula_ico)
    add_dependencies(NebulaUpdater nebula_ico)
  endif()
  target_sources(NebulaUpdater PRIVATE ${CMAKE_BINARY_DIR}/app.rc)
endif()
add_executable(nebula-manifest tools/nebula-manifest/main.cpp)
target_link_libraries(nebula-manifest PRIVATE nebula_shared)
set_target_properties(nebula-manifest PROPERTIES OUTPUT_NAME "nebula-manifest")

if(NEBULA_BUILD_TESTS)
  enable_testing()
  add_executable(nebula-tests Nebula/Tests/tests.cpp)
  target_link_libraries(nebula-tests PRIVATE nebula_shared)
  add_test(NAME nebula-tests COMMAND $<TARGET_FILE:nebula-tests>)

  # The updater's own vectors: its ZIP reader, its path rules and its record,
  # on the machine that builds it and without touching an installation.
  add_test(NAME nebula-updater COMMAND $<TARGET_FILE:NebulaUpdater> --selftest)

  # The manifest is written by the same tool a release uses, from the modules
  # that were just built, and the bootstrap then has to accept it: a fixture
  # rather than a hand-written file.
  add_test(NAME nebula-manifest
    COMMAND $<TARGET_FILE:nebula-manifest>
            --src ${CMAKE_CURRENT_SOURCE_DIR}/Resources/manifest.src.json
            --dir ${CMAKE_BINARY_DIR}
            --out ${CMAKE_BINARY_DIR}/manifest.json)
  set_tests_properties(nebula-manifest PROPERTIES FIXTURES_SETUP nebula_manifest)
  add_test(NAME nebula-selftest COMMAND $<TARGET_FILE:Nebula> --selftest)
  set_tests_properties(nebula-selftest PROPERTIES
    FIXTURES_REQUIRED nebula_manifest
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
endif()

install(TARGETS Nebula RUNTIME DESTINATION .)
install(TARGETS Nebula.Security Nebula.Network Nebula.UI LIBRARY DESTINATION . RUNTIME DESTINATION .)
install(TARGETS NebulaUpdater RUNTIME DESTINATION .)
install(TARGETS nebula-manifest RUNTIME DESTINATION tools)
install(FILES Resources/manifest.src.json DESTINATION .)
