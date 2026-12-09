# Run the product demo and check that it completes each scenario in order.
cmake_minimum_required(VERSION 3.16)

execute_process(
    COMMAND ${PJV_COMMAND}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
string(CONCAT expected
    "Factory: unauthorized provisioning denied; key reference and calibration saved\n"
    "UI: speed=1, quiet=on; invalid settings rejected\n"
    "OTA: default speed 2 -> 3; UI override, quiet mode, and threshold preserved\n"
    "Write policy: factory write raised speed threshold; UI write denied\n"
    "Reset: speed=3, quiet=off; calibration and factory key reference preserved\n"
    "UI: settings writable again after reset"
)
if(NOT "${result}" STREQUAL "0" OR NOT stdout STREQUAL expected)
    message(FATAL_ERROR "Unexpected pjv_demo result (${result}):\n${stdout}\n${stderr}")
endif()
message(STATUS "${stdout}")
