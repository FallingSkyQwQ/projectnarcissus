# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.24)
foreach(required IN ITEMS LINTER RESPONSE_FILE FIXTURE LOG_FILE)
  if(NOT DEFINED ${required})
    message(FATAL_ERROR "Missing ${required}")
  endif()
endforeach()

execute_process(
  COMMAND "${LINTER}" --max-warnings -1 "@${RESPONSE_FILE}" "${FIXTURE}"
  RESULT_VARIABLE baseline_result
  OUTPUT_VARIABLE baseline_output ERROR_VARIABLE baseline_error TIMEOUT 10)
set(baseline_log "${baseline_output}${baseline_error}")
if(NOT baseline_result STREQUAL "0" OR
   NOT baseline_log MATCHES "[[]unqualified[]]")
  message(FATAL_ERROR "Fixture must produce a warning, not a parse/import failure:\n${baseline_log}")
endif()

execute_process(
  COMMAND "${LINTER}" --max-warnings 0 "@${RESPONSE_FILE}" "${FIXTURE}"
  RESULT_VARIABLE strict_result
  OUTPUT_VARIABLE strict_output ERROR_VARIABLE strict_error TIMEOUT 10)
set(strict_log "${strict_output}${strict_error}")
file(WRITE "${LOG_FILE}"
  "baseline exit=${baseline_result}\n${baseline_log}\nstrict exit=${strict_result}\n${strict_log}")
if(strict_result STREQUAL "0" OR NOT strict_result MATCHES "^-?[0-9]+$" OR
   NOT strict_log MATCHES "[[]unqualified[]]")
  message(FATAL_ERROR "Strict lint must reject the actionable warning:\n${strict_log}")
endif()
message(STATUS "Actionable QML warning rejected: exit ${strict_result}")
