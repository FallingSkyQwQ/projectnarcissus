# SPDX-License-Identifier: GPL-3.0-only
add_executable(narcissus_accounts_tests accounts_tests.cc)
target_link_libraries(narcissus_accounts_tests PRIVATE narcissus_accounts Qt6::Test narcissus_warnings)
set_target_properties(narcissus_accounts_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
target_compile_definitions(narcissus_accounts_tests PRIVATE NARCISSUS_ACCOUNT_FIXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
add_test(NAME accounts_protocol COMMAND narcissus_accounts_tests -o "${CMAKE_CURRENT_BINARY_DIR}/accounts-results.xml,junitxml" -o -,txt)
set_tests_properties(accounts_protocol PROPERTIES TIMEOUT 60 LABELS "headless;accounts;protocol"
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QSG_RHI_BACKEND=software;QT_OPENGL=software;NARCISSUS_ALLOW_DESKTOP_TESTS=0;NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP=0;NARCISSUS_ALLOW_LIVE_TESTS=0")
