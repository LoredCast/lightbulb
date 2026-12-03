# lb_embed_files(<target> NAMESPACE <ns> FILES <symbol> <path> [<symbol> <path> ...])
#
# Generates a static library exposing each file as
#   std::span<const unsigned char> <ns>::<symbol>();
# Done at build time with plain CMake so no extra tooling is needed on any platform.
function(lb_embed_files target)
  cmake_parse_arguments(ARG "" "NAMESPACE" "FILES" ${ARGN})
  set(out_dir ${CMAKE_CURRENT_BINARY_DIR}/embed)
  file(MAKE_DIRECTORY ${out_dir})
  set(header ${out_dir}/lb_assets.h)
  set(header_body "#pragma once\n#include <span>\nnamespace ${ARG_NAMESPACE} {\n")
  set(sources)
  list(LENGTH ARG_FILES n)
  math(EXPR last "${n} - 1")
  foreach(i RANGE 0 ${last} 2)
    math(EXPR j "${i} + 1")
    list(GET ARG_FILES ${i} sym)
    list(GET ARG_FILES ${j} path)
    set(src ${out_dir}/${sym}.cpp)
    add_custom_command(
      OUTPUT ${src}
      COMMAND ${CMAKE_COMMAND} -DIN=${path} -DOUT=${src} -DSYM=${sym} -DNS=${ARG_NAMESPACE}
              -P ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/EmbedOne.cmake
      DEPENDS ${path} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/EmbedOne.cmake
      COMMENT "Embedding ${sym}")
    list(APPEND sources ${src})
    string(APPEND header_body "std::span<const unsigned char> ${sym}();\n")
  endforeach()
  string(APPEND header_body "}\n")
  file(WRITE ${header} "${header_body}")
  add_library(${target} STATIC ${sources})
  target_include_directories(${target} PUBLIC ${out_dir})
  target_compile_features(${target} PUBLIC cxx_std_20)
endfunction()
