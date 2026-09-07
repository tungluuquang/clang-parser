cmake_minimum_required(VERSION 3.20)
project(clang_parser C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(LLVM REQUIRED CONFIG)
find_package(Clang REQUIRED CONFIG)

message(STATUS "Found LLVM  ${LLVM_PACKAGE_VERSION}  at ${LLVM_DIR}")
message(STATUS "Found Clang at ${Clang_DIR}")

include_directories(
    ${LLVM_INCLUDE_DIRS}
    ${CLANG_INCLUDE_DIRS}
)
add_definitions(${LLVM_DEFINITIONS})

set(PARSER_CORE_SOURCES
    src/Errors.cpp
    src/ParserContext.cpp
    src/PathUtils.cpp
    src/ASTCache.cpp
    src/JSONSerializer.cpp
)

set(PARSER_CLANG_SOURCES
    src/SourceUtils.cpp
    src/NodeRegistry.cpp
    src/StmtSerializer.cpp
    src/OutputIndex.cpp
    src/OutputWriter.cpp
    src/ClangResource.cpp
    src/TypeAutogen.cpp
    src/CFGBuilder.cpp
    src/CustomCfgBuilder.cpp
    src/ExtractorRegistry.cpp
    src/CursorExtractor.cpp
    src/IncludeExtractor.cpp
    src/MacroExtractor.cpp
    src/DiagExtractor.cpp
    src/ASTExtractor.cpp
    src/CompilationService.cpp
    src/CLI.cpp
    src/main.cpp
)

add_library(parser_core STATIC ${PARSER_CORE_SOURCES})
target_include_directories(parser_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# parser_core is linked into clang_parser without a direct LLVM link —
# clangTooling already pulls in LLVM; linking Support twice crashes at runtime.

add_executable(clang_parser ${PARSER_CLANG_SOURCES})
target_link_libraries(clang_parser PRIVATE parser_core)
target_include_directories(clang_parser PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

macro(link_clang_target target)
  target_link_libraries(${target} PRIVATE
      clangTooling
      clangIndex
      clangASTMatchers
      clangFrontend
      clangDriver
      clangSerialization
      clangParse
      clangSema
      clangAnalysis
      clangAST
      clangRewrite
      clangLex
      clangBasic
  )
endmacro()

link_clang_target(clang_parser)

install(TARGETS clang_parser RUNTIME DESTINATION bin)

option(PARSER_BUILD_TESTS "Build parser unit tests" ON)
if(PARSER_BUILD_TESTS)
  enable_testing()

  llvm_map_components_to_libnames(PARSER_TEST_LLVM_LIBS Support)

  add_executable(ast_cache_test tests/ast_cache_test.cpp)
  target_link_libraries(ast_cache_test PRIVATE parser_core ${PARSER_TEST_LLVM_LIBS})
  target_include_directories(ast_cache_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

  add_test(NAME ast_cache_test COMMAND ast_cache_test)

  add_test(
    NAME golden_sample_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_golden_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/sample/sample.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden
  )

  add_test(
    NAME auto_decltype_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_auto_decltype_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/auto_decltype.cpp
  )

  add_test(
    NAME integration_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_integration_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}
  )

  add_test(
    NAME runtime_api_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_runtime_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}
  )

  add_test(
    NAME gateway_api_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_gateway_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}
  )

  add_test(
    NAME pch_layer_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_pch_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}
  )

  add_test(
    NAME art_storage_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_art_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}
  )

  add_test(
    NAME extractor_plugin_test
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_extractor_test.sh
            $<TARGET_FILE:clang_parser>
            ${CMAKE_CURRENT_SOURCE_DIR}
  )
endif()