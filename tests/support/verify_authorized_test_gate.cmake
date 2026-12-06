# SPDX-License-Identifier: GPL-3.0-only
# Regression fixtures use only CMake/mock console programs, never the actual
# native Qt executable, network/JRE installer or Java game.
get_filename_component(gate_report_dir "${REPORT}" DIRECTORY)
set(gate_build "${gate_report_dir}/authorized-gate-ninja-fixture")
set(gate_source "${CMAKE_CURRENT_LIST_DIR}/fixtures/authorization")
execute_process(COMMAND "${CMAKE_COMMAND}" -G Ninja -S "${gate_source}" -B "${gate_build}"
  -DNARCISSUS_NATIVE_GUI_TESTS=ON -DNARCISSUS_LIVE_TESTS=ON
  -DNARCISSUS_LIVE_MINECRAFT_DESKTOP_TESTS=ON
  -DNARCISSUS_BUILD_PURE_POLICY_TESTS=OFF
  RESULT_VARIABLE gate_configure OUTPUT_VARIABLE gate_output ERROR_VARIABLE gate_error TIMEOUT 15)
if(NOT gate_configure STREQUAL "0")
  message(FATAL_ERROR "Mock gate fixture configuration failed: ${gate_output}${gate_error}")
endif()
file(WRITE "${gate_report_dir}/gate-configure.log" "${gate_output}${gate_error}")
foreach(permission IN ITEMS NARCISSUS_ALLOW_DESKTOP_TESTS
    NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP NARCISSUS_ALLOW_LIVE_TESTS)
  if(DEFINED ENV{${permission}})
    set(saved_${permission} "$ENV{${permission}}")
  endif()
endforeach()
foreach(case IN ITEMS deny_zero deny_unset deny_invalid)
  foreach(permission IN ITEMS NARCISSUS_ALLOW_DESKTOP_TESTS
      NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP NARCISSUS_ALLOW_LIVE_TESTS)
    if(case STREQUAL "deny_unset")
      unset(ENV{${permission}})
    elseif(case STREQUAL "deny_invalid")
      set(ENV{${permission}} "true")
    else()
      set(ENV{${permission}} "0")
    endif()
  endforeach()
  # Bare, unfiltered CTest in a cached opt-in build: all registrations run their
  # wrapper, all three must SKIP before even the mock console child is invoked.
  execute_process(COMMAND "${CTEST}" --output-on-failure --output-junit "${case}.xml"
    WORKING_DIRECTORY "${gate_build}" RESULT_VARIABLE gate_result
    OUTPUT_VARIABLE gate_output ERROR_VARIABLE gate_error TIMEOUT 15)
  file(WRITE "${gate_report_dir}/gate-${case}.log" "${gate_output}${gate_error}")
  if(NOT gate_result STREQUAL "0" OR EXISTS "${gate_build}/invocations")
    message(FATAL_ERROR "Denied bare CTest invoked a mock child or failed: ${gate_output}${gate_error}")
  endif()
  file(READ "${gate_build}/${case}.xml" junit)
  string(REGEX MATCHALL "<skipped" skips "${junit}")
  list(LENGTH skips skip_count)
  if(NOT skip_count EQUAL 3)
    message(FATAL_ERROR "Denied bare CTest must explicitly skip all three native/live mock registrations")
  endif()
endforeach()
foreach(permission IN ITEMS NARCISSUS_ALLOW_DESKTOP_TESTS
    NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP NARCISSUS_ALLOW_LIVE_TESTS)
  if(DEFINED saved_${permission})
    set(ENV{${permission}} "${saved_${permission}}")
  else()
    unset(ENV{${permission}})
  endif()
endforeach()
execute_process(COMMAND "${CTEST}" --show-only=json-v1
  WORKING_DIRECTORY "${gate_build}" RESULT_VARIABLE gate_result
  OUTPUT_VARIABLE gate_listing ERROR_VARIABLE gate_error TIMEOUT 10)
if(NOT gate_result STREQUAL "0")
  message(FATAL_ERROR "Mock registration listing failed: ${gate_error}")
endif()
set(gate_verifier "${CMAKE_CURRENT_LIST_DIR}/verify_test_policy.cmake")
file(WRITE "${gate_report_dir}/gate-valid.json" "${gate_listing}")
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DLISTING_INPUT=${gate_report_dir}/gate-valid.json"
  "-DREPORT=${gate_report_dir}/gate-valid-checked.json" "-DPRESETS=${PRESETS}"
  -P "${gate_verifier}" RESULT_VARIABLE gate_result
  OUTPUT_VARIABLE gate_output ERROR_VARIABLE gate_error TIMEOUT 10)
if(NOT gate_result STREQUAL "0")
  message(FATAL_ERROR "Valid guarded fixture metadata rejected: ${gate_output}${gate_error}")
endif()
function(require_gate_metadata_rejection name listing expected_error)
  file(WRITE "${gate_report_dir}/gate-${name}.json" "${listing}")
  if(ARGC GREATER 3)
    set(preset_file "${ARGV3}")
  else()
    set(preset_file "${PRESETS}")
  endif()
  execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DLISTING_INPUT=${gate_report_dir}/gate-${name}.json"
    "-DREPORT=${gate_report_dir}/gate-${name}-checked.json"
    "-DPRESETS=${preset_file}" -P "${gate_verifier}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 10)
  if(result STREQUAL "0" OR NOT "${output}${error}" MATCHES "${expected_error}")
    message(FATAL_ERROR "Invalid ${name} metadata must be rejected: ${output}${error}")
  endif()
  file(WRITE "${gate_report_dir}/gate-${name}-rejected.log" "${output}${error}")
endfunction()
# Locate environment properties by name; don't depend on CTest property order.
foreach(test_index IN ITEMS 0 1 2)
  string(JSON property_count LENGTH "${gate_listing}" tests ${test_index} properties)
  math(EXPR property_last "${property_count} - 1")
  foreach(property RANGE ${property_last})
    string(JSON key GET "${gate_listing}" tests ${test_index} properties ${property} name)
    if(key STREQUAL "ENVIRONMENT")
      set(env_${test_index} ${property})
    elseif(key STREQUAL "SKIP_REGULAR_EXPRESSION")
      set(skip_${test_index} ${property})
    endif()
  endforeach()
endforeach()
foreach(test_index IN ITEMS 0 1 2)
  if(test_index EQUAL 0)
    set(permission NARCISSUS_ALLOW_DESKTOP_TESTS)
  elseif(test_index EQUAL 1)
    set(permission NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP)
  else()
    set(permission NARCISSUS_ALLOW_LIVE_TESTS)
  endif()
  string(JSON env_length LENGTH "${gate_listing}" tests ${test_index} properties ${env_${test_index}} value)
  string(JSON invalid SET "${gate_listing}" tests ${test_index} properties ${env_${test_index}} value ${env_length}
    "\"${permission}=1\"")
  require_gate_metadata_rejection("self-authorize-${test_index}" "${invalid}" "registration must not supply execution authorization")
  string(JSON invalid SET "${gate_listing}" tests ${test_index} command "[\"${CMAKE_COMMAND}\",\"unguarded-mock-program\"]")
  require_gate_metadata_rejection("unguarded-${test_index}" "${invalid}" "must use the guarded CMake command")
endforeach()
string(JSON invalid SET "${gate_listing}" tests 0 properties ${env_0} value 0 "\"QT_QPA_PLATFORM=windows\"")
require_gate_metadata_rejection("stored-native-backend" "${invalid}" "missing safe environment|unsafe QPA environment")
string(JSON invalid REMOVE "${gate_listing}" tests 0 properties ${skip_0})
require_gate_metadata_rejection("missing-skip-marker" "${invalid}" "skip marker")
string(JSON property_count LENGTH "${gate_listing}" tests 1 properties)
string(JSON invalid SET "${gate_listing}" tests 1 properties ${property_count}
  "{\"name\":\"ENVIRONMENT_MODIFICATION\",\"value\":[\"NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP=set:1\"]}")
require_gate_metadata_rejection("env-modification-authorize" "${invalid}" "unsafe environment modification")
file(READ "${PRESETS}" gate_presets)
string(JSON invalid_presets SET "${gate_presets}" testPresets 2 environment
  "{\"NARCISSUS_ALLOW_DESKTOP_TESTS\":\"1\"}")
file(WRITE "${gate_report_dir}/gate-self-authorizing-presets.json" "${invalid_presets}")
require_gate_metadata_rejection("preset-authorize" "${gate_listing}" "Preset must not supply execution authorization"
  "${gate_report_dir}/gate-self-authorizing-presets.json")
message(STATUS "Mock gate proof: 3 cached native/live registrations SKIP under 0/unset/invalid execution env; no children invoked; 10 invalid metadata/preset cases rejected")
