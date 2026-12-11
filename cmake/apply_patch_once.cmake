if(NOT DEFINED PATCH_FILE)
  message(FATAL_ERROR "PATCH_FILE is required")
endif()

execute_process(
  COMMAND git apply --check --ignore-whitespace --unidiff-zero "${PATCH_FILE}"
  RESULT_VARIABLE patch_check_result
  OUTPUT_VARIABLE patch_check_output
  ERROR_VARIABLE patch_check_error
)

if(patch_check_result EQUAL 0)
  execute_process(
    COMMAND git apply --ignore-whitespace --unidiff-zero "${PATCH_FILE}"
    RESULT_VARIABLE patch_result
    OUTPUT_VARIABLE patch_output
    ERROR_VARIABLE patch_error
  )
  if(NOT patch_result EQUAL 0)
    message(FATAL_ERROR
      "Failed to apply patch: ${PATCH_FILE}\n${patch_output}${patch_error}")
  endif()
  return()
endif()

execute_process(
  COMMAND git apply --reverse --check --ignore-whitespace --unidiff-zero "${PATCH_FILE}"
  RESULT_VARIABLE reverse_check_result
  OUTPUT_VARIABLE reverse_check_output
  ERROR_VARIABLE reverse_check_error
)

if(reverse_check_result EQUAL 0)
  message(STATUS "Patch already applied: ${PATCH_FILE}")
  return()
endif()

message(FATAL_ERROR
  "Patch cannot be applied cleanly: ${PATCH_FILE}\n"
  "${patch_check_output}${patch_check_error}"
  "${reverse_check_output}${reverse_check_error}")
