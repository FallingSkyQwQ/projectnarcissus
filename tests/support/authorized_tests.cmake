# SPDX-License-Identifier: GPL-3.0-only
# Availability (CMake options) is never authorization (fresh process env).
function(narcissus_add_authorized_test name kind program)
  set(arguments ${ARGN})
  set(guard "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/run_authorized_test.cmake")
  add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}"
    "-DTEST_KIND=${kind}" "-DTEST_PROGRAM=${program}"
    "-DTEST_ARGUMENTS=${arguments}"
    -P "${guard}")
  set_tests_properties(${name} PROPERTIES
    SKIP_REGULAR_EXPRESSION "NARCISSUS_TEST_SKIP:")
endfunction()
