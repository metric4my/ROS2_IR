cmake_minimum_required(VERSION 3.16)
project(ros2_semantic_analyzer VERSION 0.1.0 LANGUAGES CXX)

option(ROS2SA_BUILD_TESTS "Build dependency-free core tests" ON)
option(ROS2SA_BUILD_CLANG "Build the Clang LibTooling analyzer" ON)
option(ROS2SA_BUILD_INTEGRATION_TESTS "Build tests requiring Clang and ROS2" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(ros2sa_core
  src/abstract_object.cpp
  src/compilation_database.cpp
  src/global_symbol_index.cpp
  src/interprocedural_lockset.cpp
  src/json_exporter.cpp
  src/lockset_json_exporter.cpp
  src/lock_state.cpp
  src/lockset_analysis.cpp
  src/lock_semantic_model.cpp
  src/project_aggregator.cpp
  src/semantic_catalog.cpp
  src/simple_json.cpp
  src/stable_id.cpp
)
target_include_directories(ros2sa_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(ROS2SA_BUILD_CLANG)
  find_package(LLVM REQUIRED CONFIG)
  find_package(Clang REQUIRED CONFIG)
  if(LLVM_PACKAGE_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "LLVM/Clang 14 or newer is required")
  endif()
  include(CheckIncludeFileCXX)
  set(CMAKE_REQUIRED_INCLUDES ${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS})
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  check_include_file_cxx("clang/Analysis/FlowSensitive/DataflowAnalysis.h" ROS2SA_HAS_FLOW_SENSITIVE_HEADER)
  unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
  unset(CMAKE_REQUIRED_INCLUDES)
  message(STATUS "FlowSensitive public header: ${ROS2SA_HAS_FLOW_SENSITIVE_HEADER}; "
                 "lock lattice uses the public CFG fallback behind ClangDataflowAdapter")
  add_library(ros2sa_clang
    src/callable_resolver.cpp
    src/clang_dataflow_adapter.cpp
    src/clang_lockset_runner.cpp
    src/clang_semantic_service.cpp
    src/cpp_fact_collector.cpp
    src/project_driver.cpp
    src/ros2_extractor.cpp
  )
  target_include_directories(ros2sa_clang SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS})
  target_compile_definitions(ros2sa_clang PRIVATE
    ROS2SA_FLOW_SENSITIVE_HEADER_AVAILABLE=$<BOOL:${ROS2SA_HAS_FLOW_SENSITIVE_HEADER}>
    ROS2SA_LOCKSET_PUBLIC_CFG_FALLBACK=1)
  target_link_libraries(ros2sa_clang PUBLIC ros2sa_core PRIVATE
    clangTooling clangFrontend clangASTMatchers clangIndex clangAST clangLex
    clangSerialization clangToolingCore clangBasic LLVMCore LLVMSupport)
  add_executable(ros2_semantic_analyzer src/main.cpp)
  target_link_libraries(ros2_semantic_analyzer PRIVATE ros2sa_clang)
  install(TARGETS ros2_semantic_analyzer RUNTIME DESTINATION bin)
endif()

if(ROS2SA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
