# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(narcissus_authorization_fixture LANGUAGES NONE)
include(CTest)
include("${CMAKE_CURRENT_LIST_DIR}/../../authorized_tests.cmake")
# Deliberately cached ON: these values only make registrations available.
option(NARCISSUS_NATIVE_GUI_TESTS "Mock native availability" ON)
option(NARCISSUS_LIVE_TESTS "Mock live availability" ON)
option(NARCISSUS_LIVE_MINECRAFT_DESKTOP_TESTS "Mock game availability" ON)
foreach(kind IN ITEMS native live_minecraft live_network)
  narcissus_add_authorized_test(mock_${kind} ${kind} "${CMAKE_COMMAND}"
    "-DMARKER_DIR=${CMAKE_CURRENT_BINARY_DIR}/invocations"
    "-DKIND=${kind}" -P "${CMAKE_CURRENT_LIST_DIR}/mock_console_child.cmake")
  set_tests_properties(mock_${kind} PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QSG_RHI_BACKEND=software;QT_OPENGL=software")
endforeach()
set_tests_properties(mock_native PROPERTIES LABELS "native;interactive")
set_tests_properties(mock_live_minecraft PROPERTIES LABELS "native;interactive;live;minecraft")
set_tests_properties(mock_live_network PROPERTIES LABELS "headless;live;network")
option(NARCISSUS_BUILD_PURE_POLICY_TESTS "Build GUI-less raw argument helper tests" OFF)
if(NARCISSUS_BUILD_PURE_POLICY_TESTS)
  enable_language(CXX)
  find_package(Qt6 6.12.1 EXACT REQUIRED COMPONENTS Core Test)
  set(CMAKE_AUTOMOC ON)
  set(CMAKE_CXX_STANDARD 20)
  get_filename_component(source_root "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
  add_executable(narcissus_pure_policy_tests "${source_root}/tests/support/test_policy_tests.cc")
  target_include_directories(narcissus_pure_policy_tests PRIVATE "${source_root}/src")
  target_link_libraries(narcissus_pure_policy_tests PRIVATE Qt6::Core Qt6::Test)
  # Existing CLI probes compile but are NEVER selected in this pure fixture.
  target_compile_definitions(narcissus_pure_policy_tests PRIVATE
    NARCISSUS_POLICY_MINECRAFT="never-execute-interactive-program")
  add_test(NAME pure_raw_argument_policy COMMAND narcissus_pure_policy_tests
    BackendPermissionIsExplicit BootstrapDefaultsBeforeGuiApplication
    RawPlatformArgumentsAfterTerminator RawLiveMarkerAfterTerminator
    LiveMinecraftNeedsIndependentAuthorization
    -o "${CMAKE_CURRENT_BINARY_DIR}/pure-policy-results.xml,junitxml" -o -,txt)
  set_tests_properties(pure_raw_argument_policy PROPERTIES LABELS "headless;policy"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QSG_RHI_BACKEND=software;QT_OPENGL=software;NARCISSUS_ALLOW_DESKTOP_TESTS=0;NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP=0;NARCISSUS_ALLOW_LIVE_TESTS=0")
endif()
