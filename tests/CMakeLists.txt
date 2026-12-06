# Local defaults must never create desktop windows, including on Windows.
include(support/authorized_tests.cmake)
option(NARCISSUS_NATIVE_GUI_TESTS "Make native/interactive Windows tests available (execution permission required)" OFF)
option(NARCISSUS_LIVE_TESTS "Enable opt-in official network and fresh JRE install test" OFF)
option(NARCISSUS_LIVE_MINECRAFT_DESKTOP_TESTS "Make live Minecraft Java GUI test available (execution permission required)" OFF)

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
    LABELS "qml")
endif()

add_executable(narcissus_runtime_tests runtime/runtime_services_tests.cc)
target_link_libraries(narcissus_runtime_tests PRIVATE narcissus_qt Qt6::Test narcissus_warnings)
set_target_properties(narcissus_runtime_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
target_compile_definitions(narcissus_runtime_tests PRIVATE NARCISSUS_LIVE_ROOT="${PROJECT_SOURCE_DIR}/build/.local")
add_test(NAME runtime_services COMMAND narcissus_runtime_tests
  -o "${CMAKE_CURRENT_BINARY_DIR}/runtime-results.xml,junitxml" -o -,txt)
set_tests_properties(runtime_services PROPERTIES TIMEOUT 180)
if(NARCISSUS_LIVE_TESTS)
  narcissus_add_authorized_test(runtime_services_live live_network
    "$<TARGET_FILE:narcissus_runtime_tests>" --live-test)
  set_tests_properties(runtime_services_live PROPERTIES TIMEOUT 1200 LABELS "live;network")
endif()

if(TARGET narcissus_window)
  # Deliberately omit font resources: missing packaging must not claim a loaded
  # brand face or silently authorize a system-font wordmark.
  add_executable(narcissus_brand_font_failure_tests window/brand_font_failure_tests.cc)
  target_link_libraries(narcissus_brand_font_failure_tests PRIVATE
    narcissus_typography narcissus_warnings Qt6::Gui)
  set_target_properties(narcissus_brand_font_failure_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
  add_test(NAME brand_font_missing COMMAND narcissus_brand_font_failure_tests)
  set_tests_properties(brand_font_missing PROPERTIES TIMEOUT 15
    LABELS "font;qml")
  qt_add_executable(narcissus_window_tests
    window/window_controller_tests.cc
    "${PROJECT_SOURCE_DIR}/src/app/qml_types.h"
    "${PROJECT_SOURCE_DIR}/src/app/translation_manager.cc"
    "${PROJECT_SOURCE_DIR}/src/app/translation_manager.h")
  foreach(qml_file IN LISTS NARCISSUS_APP_QML_FILES)
    get_filename_component(qml_name "${qml_file}" NAME)
    set_source_files_properties("${qml_file}" PROPERTIES
      QT_RESOURCE_ALIAS "qml/${qml_name}")
    if(qml_name STREQUAL "Theme.qml")
      set_source_files_properties("${qml_file}" PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
    endif()
  endforeach()
  qt_add_qml_module(narcissus_window_tests
    URI Narcissus VERSION 1.0
    QML_FILES ${NARCISSUS_APP_QML_FILES})
  target_include_directories(narcissus_window_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/app")
  target_link_libraries(narcissus_window_tests PRIVATE narcissus_window narcissus_typography
    narcissus_qt narcissus_warnings Qt6::Test Qt6::Gui Qt6::Quick
    Qt6::QuickControls2 Qt6::QuickDialogs2 Qt6::Svg)
  set_target_properties(narcissus_window_tests PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
  qt_add_resources(narcissus_window_tests window_icons PREFIX "/icons"
    BASE "${PROJECT_SOURCE_DIR}/assets/icons" FILES ${NARCISSUS_APP_ICON_FILES})
  qt_add_resources(narcissus_window_tests window_fonts PREFIX "/fonts"
    BASE "${PROJECT_SOURCE_DIR}/assets/fonts" FILES ${NARCISSUS_APP_FONT_FILES})
  qt_add_resources(narcissus_window_tests window_catalogs PREFIX "/i18n"
    BASE "${PROJECT_BINARY_DIR}/src/app" FILES ${NARCISSUS_QM_FILES})
  target_compile_definitions(narcissus_window_tests PRIVATE
    NARCISSUS_WINDOW_REPORT_ROOT="${CMAKE_CURRENT_BINARY_DIR}"
    NARCISSUS_MINECRAFT_FIXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/minecraft/fixtures"
    NARCISSUS_MCP_ASSET_ROOT="${PROJECT_SOURCE_DIR}/.local/icons"
    NARCISSUS_FONT_ASSET_ROOT="${PROJECT_SOURCE_DIR}/assets/fonts")
  add_test(NAME window_chrome COMMAND narcissus_window_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/window-results.xml,junitxml" -o -,txt)
  set_tests_properties(window_chrome PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE
    LABELS "qml;synthetic" ENVIRONMENT "QT_SCALE_FACTOR=1")
  add_test(NAME window_chrome_dpi2 COMMAND narcissus_window_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/window-dpi2-results.xml,junitxml" -o -,txt)
  set_tests_properties(window_chrome_dpi2 PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE
    LABELS "qml;synthetic" ENVIRONMENT "QT_SCALE_FACTOR=2")
  # Never infer desktop permission from WIN32. Normal test presets exclude these
  # labels even in an explicitly opted-in build; native-manual selects them.
  if(NARCISSUS_NATIVE_GUI_TESTS AND WIN32)
    foreach(scale IN ITEMS 1 2)
      narcissus_add_authorized_test(window_chrome_native_dpi${scale} native
        "$<TARGET_FILE:narcissus_window_tests>"
        -o "${CMAKE_CURRENT_BINARY_DIR}/window-native-dpi${scale}-results.xml,junitxml" -o -,txt)
      set_tests_properties(window_chrome_native_dpi${scale} PROPERTIES
        TIMEOUT 120 RUN_SERIAL TRUE LABELS "native;interactive"
        ENVIRONMENT "QT_SCALE_FACTOR=${scale}")
    endforeach()
  endif()
endif()

add_executable(narcissus_versions_tests versions/version_metadata_tests.cc)
target_link_libraries(narcissus_versions_tests PRIVATE narcissus_qt Qt6::Test narcissus_warnings)
set_target_properties(narcissus_versions_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
target_compile_definitions(narcissus_versions_tests PRIVATE
  NARCISSUS_VERSION_FIXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/versions/fixtures"
  NARCISSUS_VERSION_OFFICIAL_ROOT="${PROJECT_SOURCE_DIR}/.local/version-fixtures")
add_test(NAME version_metadata COMMAND narcissus_versions_tests
  -o "${CMAKE_CURRENT_BINARY_DIR}/versions-results.xml,junitxml" -o -,txt)
set_tests_properties(version_metadata PROPERTIES TIMEOUT 90)

add_executable(narcissus_minecraft_tests minecraft/minecraft_tests.cc)
target_link_libraries(narcissus_minecraft_tests PRIVATE narcissus_qt Qt6::Test narcissus_warnings)
set_target_properties(narcissus_minecraft_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
target_compile_definitions(narcissus_minecraft_tests PRIVATE
  NARCISSUS_LIVE_TESTS_ENABLED=$<BOOL:${NARCISSUS_LIVE_TESTS}>
  NARCISSUS_MINECRAFT_FIXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/minecraft/fixtures"
  NARCISSUS_MINECRAFT_LIVE_ROOT="${PROJECT_SOURCE_DIR}/build/.local")
add_dependencies(narcissus_minecraft_tests narcissus_game_host)
add_test(NAME minecraft COMMAND narcissus_minecraft_tests
  -o "${CMAKE_CURRENT_BINARY_DIR}/minecraft-results.xml,junitxml" -o -,txt)
set_tests_properties(minecraft PROPERTIES TIMEOUT 180)
if(NARCISSUS_LIVE_TESTS AND NARCISSUS_LIVE_MINECRAFT_DESKTOP_TESTS)
  narcissus_add_authorized_test(minecraft_live live_minecraft
    "$<TARGET_FILE:narcissus_minecraft_tests>" --live-minecraft-test)
  set_tests_properties(minecraft_live PROPERTIES TIMEOUT 3600
    LABELS "live;network;minecraft;native;interactive")
endif()

# GUI-less policy regression: pure Win32 argument inspection and denied CLI
# probes only, never a windows-QPA or live GUI launch.
add_executable(narcissus_test_policy_tests support/test_policy_tests.cc)
target_link_libraries(narcissus_test_policy_tests PRIVATE Qt6::Core Qt6::Test narcissus_warnings)
target_include_directories(narcissus_test_policy_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
set_target_properties(narcissus_test_policy_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_dependencies(narcissus_test_policy_tests narcissus_minecraft_tests)
target_compile_definitions(narcissus_test_policy_tests PRIVATE
  NARCISSUS_POLICY_MINECRAFT="$<TARGET_FILE:narcissus_minecraft_tests>")
if(TARGET narcissus_window_tests)
  add_dependencies(narcissus_test_policy_tests narcissus_window_tests narcissus_brand_font_failure_tests narcissus)
  target_compile_definitions(narcissus_test_policy_tests PRIVATE
    NARCISSUS_POLICY_WINDOW="$<TARGET_FILE:narcissus_window_tests>"
    NARCISSUS_POLICY_FONT="$<TARGET_FILE:narcissus_brand_font_failure_tests>"
    NARCISSUS_POLICY_APP="$<TARGET_FILE:narcissus>")
endif()
add_test(NAME test_policy COMMAND narcissus_test_policy_tests
  -o "${CMAKE_CURRENT_BINARY_DIR}/test-policy-results.xml,junitxml" -o -,txt)
set_tests_properties(test_policy PROPERTIES TIMEOUT 30 LABELS "policy")
add_test(NAME test_policy_registration COMMAND "${CMAKE_COMMAND}"
  "-DCTEST=${CMAKE_CTEST_COMMAND}" "-DBUILD_DIR=${CMAKE_BINARY_DIR}"
  "-DREPORT=${CMAKE_CURRENT_BINARY_DIR}/test-policy-registration.json"
  "-DPRESETS=${PROJECT_SOURCE_DIR}/CMakePresets.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/support/verify_test_policy.cmake")
set_tests_properties(test_policy_registration PROPERTIES TIMEOUT 15 LABELS "policy")

add_subdirectory(accounts)

# Apply to ALL ordinary registrations, not just the current GUI executables.
# Child processes inherit this; explicitly clear stale desktop permissions.
get_directory_property(registered_tests TESTS)
foreach(test IN LISTS registered_tests)
  get_test_property(${test} LABELS labels)
  # Even guarded registrations start headless. Only the authorized wrapper
  # may select a native backend, and it never grants its own permission.
  set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen" "QT_QUICK_BACKEND=software"
    "QSG_RHI_BACKEND=software" "QT_OPENGL=software"
    "QT_QPA_FONTDIR=${PROJECT_SOURCE_DIR}/assets/fonts")
  if(NOT "native" IN_LIST labels AND NOT "interactive" IN_LIST labels)
    set_property(TEST ${test} APPEND PROPERTY LABELS "headless")
  endif()
  if(NOT "native" IN_LIST labels AND NOT "interactive" IN_LIST labels AND
      NOT "live" IN_LIST labels)
    set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT
      "NARCISSUS_ALLOW_DESKTOP_TESTS=0" "NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP=0"
      "NARCISSUS_ALLOW_LIVE_TESTS=0")
  endif()
endforeach()
