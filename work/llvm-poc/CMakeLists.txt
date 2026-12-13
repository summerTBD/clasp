cmake_minimum_required(VERSION 3.20)
project(llvm_poc CXX)
set(CMAKE_CXX_STANDARD 20)

find_package(LLVM REQUIRED CONFIG)
message(STATUS "LLVM ${LLVM_PACKAGE_VERSION} at ${LLVM_DIR}")
include_directories(${LLVM_INCLUDE_DIRS})
link_directories(${LLVM_LIBRARY_DIRS})

add_executable(llvm_poc main.cpp)
# 只链接用到的组件
llvm_map_components_to_libnames(LLVM_LIBS core irreader support)
target_link_libraries(llvm_poc ${LLVM_LIBS})