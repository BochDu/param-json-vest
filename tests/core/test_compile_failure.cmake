cmake_minimum_required(VERSION 3.16)

set(build_args --build "${PJV_BUILD_DIR}" --target "${PJV_TARGET}")
if(NOT "${PJV_CONFIG}" STREQUAL "")
    list(APPEND build_args --config "${PJV_CONFIG}")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" ${build_args}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
)
if(NOT result MATCHES "^[1-9][0-9]*$" OR NOT "${stdout}\n${stderr}" MATCHES "${PJV_EXPECTED_ERROR}")
    message(FATAL_ERROR "Expected ${PJV_TARGET} to fail with '${PJV_EXPECTED_ERROR}'; exit ${result}:\n${stdout}${stderr}")
endif()
