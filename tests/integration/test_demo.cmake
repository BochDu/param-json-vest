# Run PJV_COMMAND and check the output of the in-memory save and reopen example.
cmake_minimum_required(VERSION 3.16)

execute_process(
    COMMAND ${PJV_COMMAND}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT "${result}" STREQUAL "0" OR NOT stdout STREQUAL "profile = normal\nreopened profile = eco")
    message(FATAL_ERROR "Unexpected pjv_demo result (${result}):\n${stdout}\n${stderr}")
endif()
message(STATUS "${stdout}")
