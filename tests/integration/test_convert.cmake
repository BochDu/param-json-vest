cmake_minimum_required(VERSION 3.16)

if(NOT PJV_CONVERT)
    message(FATAL_ERROR "PJV_CONVERT must point to the snapshot converter")
endif()

string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef suffix)
set(run_dir "${CMAKE_CURRENT_BINARY_DIR}/convert-test-${suffix}")
file(MAKE_DIRECTORY "${run_dir}")

function(run_convert expect_success mode input output)
    execute_process(
        COMMAND "${PJV_CONVERT}" "${mode}" "${input}" "${output}"
        WORKING_DIRECTORY "${run_dir}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE stdout
        ERROR_VARIABLE stderr
    )
    if(expect_success)
        if(NOT "${result}" STREQUAL "0")
            message(FATAL_ERROR "${mode} failed in ${run_dir}: ${result}\n${stdout}${stderr}")
        endif()
    elseif(NOT "${result}" MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "${mode} did not report a failure in ${run_dir}: ${result}\n${stdout}${stderr}")
    endif()
endfunction()

function(expect_no_output mode input)
    set(output "${run_dir}/unexpected output")
    run_convert(FALSE "${mode}" "${input}" "${output}")
    if(EXISTS "${output}")
        message(FATAL_ERROR "${mode} left output after rejecting ${input}")
    endif()
endfunction()

set(input "${run_dir}/input snapshot.json")
set(binary "${run_dir}/encoded snapshot.bin")
set(round_trip "${run_dir}/round trip.json")
set(snapshot [=[{"format":1,"default_id":"legacy-v3","groups":{"app":{"mixed":{"default":false,"explicit":"","threshold":7},"old":{"default":"legacy"},"signed-zero":{"explicit":-0},"write-lock":{"threshold":4294967295}},"other":{"explicit-only":{"explicit":true}}}}]=])
file(WRITE "${input}" "${snapshot}\n")
run_convert(TRUE json-to-bin "${input}" "${binary}")
file(READ "${binary}" magic LIMIT 4 HEX)
if(NOT "${magic}" STREQUAL "504a5642")
    message(FATAL_ERROR "Expected PJVB magic in ${binary}, found ${magic}")
endif()
run_convert(TRUE bin-to-json "${binary}" "${round_trip}")
file(READ "${round_trip}" actual)
if(NOT "${actual}" STREQUAL "${snapshot}")
    message(FATAL_ERROR "Snapshot changed in ${run_dir}:\nexpected: ${snapshot}\nactual:   ${actual}")
endif()

set(invalid_json "${run_dir}/invalid.json")
file(WRITE "${invalid_json}" [=[{"format":99,"default_id":"invalid","groups":{}}]=])
expect_no_output(json-to-bin "${invalid_json}")
set(invalid_binary "${run_dir}/invalid.bin")
file(WRITE "${invalid_binary}" "not a binary snapshot")
expect_no_output(bin-to-json "${invalid_binary}")

# A valid JSON value can be too large for the binary format's 16-bit string length.
set(oversized "${run_dir}/unrepresentable.json")
string(REPEAT "x" 65536 text)
file(WRITE "${oversized}" "{\"format\":1,\"default_id\":\"legacy-v3\",\"groups\":{\"app\":{\"long\":{\"explicit\":\"${text}\"}}}}")
expect_no_output(json-to-bin "${oversized}")

set(existing "${run_dir}/existing output")
file(WRITE "${existing}" "do not overwrite\n")
file(SHA256 "${existing}" expected_hash)
run_convert(FALSE json-to-bin "${input}" "${existing}")
file(SHA256 "${existing}" actual_hash)
if(NOT "${actual_hash}" STREQUAL "${expected_hash}")
    message(FATAL_ERROR "json-to-bin modified ${existing}")
endif()
run_convert(FALSE bin-to-json "${binary}" "${existing}")
file(SHA256 "${existing}" actual_hash)
if(NOT "${actual_hash}" STREQUAL "${expected_hash}")
    message(FATAL_ERROR "bin-to-json modified ${existing}")
endif()

file(REMOVE_RECURSE "${run_dir}")
