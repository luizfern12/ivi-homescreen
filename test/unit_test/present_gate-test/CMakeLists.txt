#
# Copyright 2026 Toyota Connected North America
#
# Licensed under the Apache License, Version 2.0 (the "License");
#

set(TESTCASE_NAME "homescreen_present_gate_ut_test_driver")
set(TESTCASE_CC test_case_present_gate.cc)

add_executable(${TESTCASE_NAME} ${TESTCASE_CC})
add_sanitizers(${TESTCASE_NAME})
target_link_libraries(${TESTCASE_NAME} PRIVATE gtest_main)
target_include_directories(${TESTCASE_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/shell)

add_test(
        NAME ${TESTCASE_NAME}
        COMMAND ${TESTCASE_NAME}
)
