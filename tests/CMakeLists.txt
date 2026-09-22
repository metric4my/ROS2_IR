set(ROS2SA_CORE_TEST_SOURCES
  core/abstract_object_test.cpp
  core/compilation_database_test.cpp
  core/identity_index_test.cpp
  core/json_exporter_test.cpp
  core/lockset_json_exporter_test.cpp
  core/lock_state_test.cpp
  core/intraprocedural_lockset_test.cpp
  core/interprocedural_lockset_test.cpp
  core/lock_semantic_model_test.cpp
  core/model_test.cpp
  core/project_aggregator_test.cpp
  core/semantic_catalog_test.cpp
)

add_executable(ros2sa_core_tests test_main.cpp ${ROS2SA_CORE_TEST_SOURCES})
target_include_directories(ros2sa_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ros2sa_core_tests PRIVATE ros2sa_core)
add_test(NAME ros2sa_core_tests COMMAND ros2sa_core_tests)

if(ROS2SA_BUILD_CLANG)
  add_executable(clang_dataflow_adapter_tests test_main.cpp clang/clang_dataflow_adapter_test.cpp)
  target_include_directories(clang_dataflow_adapter_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_include_directories(clang_dataflow_adapter_tests SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS})
  target_link_libraries(clang_dataflow_adapter_tests PRIVATE ros2sa_clang clangTooling clangAST)
  add_test(NAME clang_dataflow_adapter COMMAND clang_dataflow_adapter_tests)
  add_executable(cpp_fact_collector_tests test_main.cpp clang/cpp_fact_collector_test.cpp)
  target_include_directories(cpp_fact_collector_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_include_directories(cpp_fact_collector_tests SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS})
  target_link_libraries(cpp_fact_collector_tests PRIVATE ros2sa_clang clangTooling clangAST)
  target_compile_definitions(cpp_fact_collector_tests PRIVATE
    ROS2SA_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
  add_test(NAME cpp_fact_collector COMMAND cpp_fact_collector_tests)
endif()

if(ROS2SA_BUILD_INTEGRATION_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  foreach(fixture_name cross_tu_node callback_alias callback_group free_spin duplicate_header external_headers)
    set(fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/${fixture_name})
    set(fixture_build ${CMAKE_CURRENT_BINARY_DIR}/fixtures/${fixture_name})
    add_test(NAME configure_${fixture_name} COMMAND ${CMAKE_COMMAND} -S ${fixture} -B ${fixture_build}
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
    set_tests_properties(configure_${fixture_name} PROPERTIES FIXTURES_SETUP ${fixture_name}_build)
    add_test(NAME analyze_${fixture_name} COMMAND ${CMAKE_COMMAND}
      -DANALYZER=$<TARGET_FILE:ros2_semantic_analyzer>
      -DFIXTURE=${fixture} -DFIXTURE_BUILD=${fixture_build}
      -DSEMANTICS=${CMAKE_SOURCE_DIR}/config/ros2_semantics.json
      -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/${fixture_name}.json
      -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/run_fixture.cmake)
    set_tests_properties(analyze_${fixture_name} PROPERTIES FIXTURES_REQUIRED ${fixture_name}_build)
  endforeach()
endif()
