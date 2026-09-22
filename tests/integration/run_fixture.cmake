if(NOT DEFINED ANALYZER OR NOT DEFINED FIXTURE OR NOT DEFINED OUTPUT)
  message(FATAL_ERROR "ANALYZER, FIXTURE, and OUTPUT are required")
endif()
execute_process(COMMAND ${ANALYZER} --project-root ${FIXTURE} --build-root ${FIXTURE_BUILD}
  --semantics ${SEMANTICS} --output ${OUTPUT} RESULT_VARIABLE analyzer_status)
if(NOT analyzer_status EQUAL 0)
  message(FATAL_ERROR "Analyzer failed with ${analyzer_status}")
endif()
execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/assert_shape.py
  ${OUTPUT} ${FIXTURE}/expected.shape.json RESULT_VARIABLE assertion_status)
if(NOT assertion_status EQUAL 0)
  message(FATAL_ERROR "Fixture assertion failed with ${assertion_status}")
endif()
