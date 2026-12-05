add_executable(narcissus_foundation_tests foundation/foundation_tests.cc)
target_link_libraries(narcissus_foundation_tests PRIVATE narcissus_qt Qt6::Test narcissus_warnings)
set_target_properties(narcissus_foundation_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME foundation COMMAND narcissus_foundation_tests
  -o "${CMAKE_CURRENT_BINARY_DIR}/foundation-results.xml,junitxml" -o -,txt)
set_tests_properties(foundation PROPERTIES TIMEOUT 90)
add_executable(narcissus_core_tests core/core_tests.cc)
target_link_libraries(narcissus_core_tests PRIVATE narcissus_qt Qt6::Test
  narcissus_warnings)
set_target_properties(narcissus_core_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME core COMMAND narcissus_core_tests
  -o "${CMAKE_CURRENT_BINARY_DIR}/core-results.xml,junitxml" -o -,txt)
set_tests_properties(core PROPERTIES TIMEOUT 30)
if(TARGET narcissus)
  target_compile_definitions(narcissus_foundation_tests PRIVATE NARCISSUS_TEST_APP)
  add_dependencies(narcissus_foundation_tests narcissus)
  add_test(NAME qml_lint_warning_gate COMMAND ${CMAKE_COMMAND}
    "-DLINTER=$<TARGET_FILE:Qt6::qmllint>"
    "-DRESPONSE_FILE=${NARCISSUS_QMLLINT_RESPONSE}"
    "-DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/qml/fixtures/UnqualifiedAccess.qml"
    "-DLOG_FILE=${CMAKE_CURRENT_BINARY_DIR}/qml-lint-warning.log"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/qml/verify_qml_lint.cmake")
  set_tests_properties(qml_lint_warning_gate PROPERTIES TIMEOUT 30
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/src/app")
  qt_add_resources(narcissus_foundation_tests foundation_catalogs PREFIX "/i18n"
    BASE "${PROJECT_BINARY_DIR}/src/app" FILES ${NARCISSUS_QM_FILES})
  target_compile_definitions(narcissus_foundation_tests PRIVATE NARCISSUS_TEST_CATALOGS)
  qt_add_resources(narcissus_core_tests test_catalogs PREFIX "/i18n"
    BASE "${PROJECT_BINARY_DIR}/src/app" FILES ${NARCISSUS_QM_FILES})
  target_compile_definitions(narcissus_core_tests PRIVATE NARCISSUS_TEST_CATALOGS)
  add_test(NAME qml_smoke COMMAND narcissus --smoke-test)
  set_tests_properties(qml_smoke PROPERTIES TIMEOUT 15
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
endif()

add_executable(narcissus_runtime_tests runtime/runtime_services_tests.cc)
target_link_libraries(narcissus_runtime_tests PRIVATE narcissus_qt Qt6::Test narcissus_warnings)
set_target_properties(narcissus_runtime_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
target_compile_definitions(narcissus_runtime_tests PRIVATE NARCISSUS_LIVE_ROOT="${PROJECT_SOURCE_DIR}/build/.local")
add_test(NAME runtime_services COMMAND narcissus_runtime_tests
  -o "${CMAKE_CURRENT_BINARY_DIR}/runtime-results.xml,junitxml" -o -,txt)
set_tests_properties(runtime_services PROPERTIES TIMEOUT 180)
option(NARCISSUS_LIVE_TESTS "Enable opt-in official network and fresh JRE install test" OFF)
if(NARCISSUS_LIVE_TESTS)
  add_test(NAME runtime_services_live COMMAND narcissus_runtime_tests --live-test)
  set_tests_properties(runtime_services_live PROPERTIES TIMEOUT 1200 LABELS "live;network")
endif()
