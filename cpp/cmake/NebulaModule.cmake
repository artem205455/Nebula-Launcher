# nebula_add_module(<name> MODULE <static lib> SOURCES <files...>)
#
# Every module is a shared library with hidden visibility that exports exactly
# five C symbols (see Nebula/shared/abi.h). Nothing else leaves it.
function(nebula_add_module name)
  cmake_parse_arguments(ARG "" "MODULE" "SOURCES" ${ARGN})
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "nebula_add_module(${name}): no SOURCES")
  endif()

  add_library(${name} SHARED ${ARG_SOURCES})
  set_target_properties(${name} PROPERTIES
    OUTPUT_NAME "${name}"
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    VERSION "${PROJECT_VERSION}"
    SOVERSION "${PROJECT_VERSION_MAJOR}"
  )

  if(ARG_MODULE)
    target_link_libraries(${name} PRIVATE ${ARG_MODULE})
  endif()

  # The module ABI is C, so no C++ runtime type information crosses a boundary.
  target_compile_definitions(${name} PRIVATE NEBULA_MODULE_BUILD=1)

  if(WIN32)
    # A module has no import library of its own to hand out.
    set_target_properties(${name} PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
  endif()
endfunction()
