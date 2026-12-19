cmake_minimum_required(VERSION 3.20)
project(clasp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CLASP_WITH_MLIR "Build the experimental CIR -> MLIR POC (needs MLIR)" OFF)

# LLVM 23's CMake exports may omit these transitive targets on some hosts
# (the official Windows package's LLVMSupport references ZLIB::ZLIB).
if(NOT TARGET ZLIB::ZLIB)
    add_library(ZLIB::ZLIB INTERFACE IMPORTED)
endif()
if(NOT TARGET zstd::libzstd_static)
    add_library(zstd::libzstd_static INTERFACE IMPORTED)
endif()

find_package(LLVM REQUIRED CONFIG)
message(STATUS "clasp: LLVM ${LLVM_PACKAGE_VERSION}")
include_directories(${LLVM_INCLUDE_DIRS})
add_definitions(${LLVM_DEFINITIONS})

add_executable(clasp src/claspc.cpp)
target_compile_definitions(clasp PRIVATE CLASP_API)
if(WIN32)
    target_compile_definitions(clasp PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
endif()
if(MSVC)
    target_compile_options(clasp PRIVATE /utf-8)
endif()

if(CLASP_WITH_MLIR)
    find_package(MLIR REQUIRED CONFIG)
    include_directories(${MLIR_INCLUDE_DIRS})
    target_compile_definitions(clasp PRIVATE CLASP_WITH_MLIR)
endif()

llvm_map_components_to_libnames(LLVM_LIBS core support)
target_link_libraries(clasp PRIVATE ${LLVM_LIBS})
if(CLASP_WITH_MLIR)
    target_link_libraries(clasp PRIVATE MLIRIR MLIRSupport MLIRLLVMDialect)
endif()
