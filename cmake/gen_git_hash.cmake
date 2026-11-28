# Generate git build id header at build time.
# Inputs: GIT_EXECUTABLE, SOURCE_DIR, OUTPUT_FILE
execute_process(
  COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
  WORKING_DIRECTORY "${SOURCE_DIR}"
  OUTPUT_VARIABLE _hash
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
  RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0 OR _hash STREQUAL "")
  set(_hash "unknown")
endif()
execute_process(
  COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=no
  WORKING_DIRECTORY "${SOURCE_DIR}"
  OUTPUT_VARIABLE _dirty
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET)
if(_dirty)
  set(_hash "${_hash}-dirty")
endif()
set(_content "// Generated at build time by cmake/gen_git_hash.cmake\n#pragma once\nnamespace ivi { constexpr char kGitCommitHashBuild[] = \"${_hash}\"; }\n")
if(EXISTS "${OUTPUT_FILE}")
  file(READ "${OUTPUT_FILE}" _old)
  if(_old STREQUAL _content)
    return()
  endif()
endif()
file(WRITE "${OUTPUT_FILE}" "${_content}")
