cmake_minimum_required(VERSION 3.16)

if(NOT PJV_COMMAND)
    message(FATAL_ERROR "PJV_COMMAND must specify how to run the snapshot converter")
endif()

string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef suffix)
set(run_dir "${CMAKE_CURRENT_BINARY_DIR}/convert-test-${suffix}")
file(MAKE_DIRECTORY "${run_dir}")

function(run_convert expect_success input)
    execute_process(
        COMMAND ${PJV_COMMAND} "${input}" ${ARGN}
        WORKING_DIRECTORY "${run_dir}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE stdout
        ERROR_VARIABLE stderr
    )
    if(expect_success)
        if(NOT "${result}" STREQUAL "0")
            message(FATAL_ERROR "Conversion of ${input} failed: ${result}\n${stdout}${stderr}")
        endif()
    elseif(NOT "${result}" MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "Conversion of ${input} did not report a failure: ${result}\n${stdout}${stderr}")
    endif()
endfunction()

function(expect_no_output input)
    set(output "${run_dir}/unexpected output")
    run_convert(FALSE "${input}" "${output}")
    if(EXISTS "${output}")
        message(FATAL_ERROR "Conversion left output after rejecting ${input}")
    endif()
endfunction()

set(input "${run_dir}/input snapshot.json")
set(binary "${run_dir}/encoded snapshot.bin")
set(round_trip "${run_dir}/round trip.json")
set(snapshot [=[{"format":1,"default_id":"sample-defaults","groups":{"app":{"mixed":{"default":false,"explicit":"","threshold":7},"profile":{"default":"standard"},"signed-zero":{"explicit":-0},"write-lock":{"threshold":4294967295}},"other":{"explicit-only":{"explicit":true}}}}]=])
file(WRITE "${input}" "${snapshot}\n")
run_convert(TRUE "${input}" "${binary}")
file(READ "${binary}" header LIMIT 12 HEX)
if(NOT "${header}" STREQUAL "504a56420100000001000000")
    message(FATAL_ERROR "Expected a BIN v1 header for the sample snapshot, found ${header}")
endif()
run_convert(TRUE "${binary}" "${round_trip}")
file(READ "${round_trip}" actual)
if(NOT "${actual}" STREQUAL "${snapshot}")
    message(FATAL_ERROR "Snapshot changed in ${run_dir}:\nexpected: ${snapshot}\nactual:   ${actual}")
endif()

set(boundary_json "${run_dir}/edge snapshot.JSON")
set(boundary_bin "${run_dir}/edge snapshot.bin")
file(WRITE "${boundary_json}" [=[{"groups":{"\u4e2d":{"\ud83d\ude00":{"explicit":-0,"default":{"bytes":"00FF"},"threshold":4294967295.0},"decimal":{"default":5e-324,"explicit":1.7976931348623157e308}},"b":{"threshold-only":{"threshold":7e0},"empty":{"threshold":0}},"empty-group":{}},"default_id":"edge","format":10e-1}]=])
run_convert(TRUE "${boundary_json}")
file(SHA256 "${boundary_bin}" actual_hash)
if(NOT actual_hash STREQUAL "4150f8fa45d069e27e4fb528ddd0c36f1fb630a3936ace8b0976a6ab3221f934")
    message(FATAL_ERROR "BIN bytes differ from the reference codec for ${boundary_json}")
endif()
set(boundary_round_trip "${run_dir}/edge round trip.json")
configure_file("${boundary_bin}" "${run_dir}/edge round trip.BIN" COPYONLY)
run_convert(TRUE "${run_dir}/edge round trip.BIN")
run_convert(TRUE "${boundary_round_trip}" "${boundary_bin}.again")
file(SHA256 "${boundary_bin}.again" round_trip_hash)
if(NOT round_trip_hash STREQUAL actual_hash)
    message(FATAL_ERROR "BIN changed after a JSON round trip")
endif()

set(bytes_json "${run_dir}/bytes.json")
set(bytes_binary "${run_dir}/bytes.bin")
set(bytes_round_trip "${run_dir}/bytes round trip.json")
string(REPEAT "00" 43 padding)
set(bytes_snapshot "{\"format\":1,\"default_id\":\"bytes-demo\",\"groups\":{\"app\":{\"blob\":{\"default\":{\"bytes\":\"00ff${padding}\"},\"explicit\":{\"bytes\":\"ff00${padding}\"},\"threshold\":7},\"string\":{\"explicit\":\"00ff\"}}}}")
file(WRITE "${bytes_json}" "${bytes_snapshot}")
run_convert(TRUE "${bytes_json}" "${bytes_binary}")
file(READ "${bytes_binary}" header LIMIT 12 HEX)
if(NOT "${header}" STREQUAL "504a56420100000001000000")
    message(FATAL_ERROR "Expected a v1 header for the byte snapshot, found ${header}")
endif()
run_convert(TRUE "${bytes_binary}" "${bytes_round_trip}")
file(READ "${bytes_round_trip}" actual)
if(NOT "${actual}" STREQUAL "${bytes_snapshot}")
    message(FATAL_ERROR "Byte snapshot changed in ${run_dir}")
endif()

string(ASCII 240 159 152 128 unicode_utf8)
set(unicode_snapshot [=[{"format":1,"default_id":"unicode","groups":{"app":{"text":{"explicit":"\uD83D\uDE00"}}}}]=])
set(unicode_json "${run_dir}/unicode-${unicode_utf8}.json")
set(escaped_bin "${run_dir}/escaped.bin")
set(utf8_bin "${run_dir}/utf8-${unicode_utf8}.bin")
set(unicode_round_trip "${run_dir}/round trip-${unicode_utf8}.json")
file(WRITE "${unicode_json}" "${unicode_snapshot}")
run_convert(TRUE "${unicode_json}" "${escaped_bin}")
string(REPLACE [=[\uD83D\uDE00]=] "${unicode_utf8}" unicode_snapshot "${unicode_snapshot}")
file(WRITE "${unicode_json}" "${unicode_snapshot}")
run_convert(TRUE "${unicode_json}" "${utf8_bin}")
file(READ "${escaped_bin}" escaped_hex HEX)
file(READ "${utf8_bin}" utf8_hex HEX)
if(NOT escaped_hex STREQUAL utf8_hex OR NOT utf8_hex MATCHES "f09f9880")
    message(FATAL_ERROR "Escaped and raw Unicode must produce the same UTF-8 BIN record")
endif()
run_convert(TRUE "${utf8_bin}" "${unicode_round_trip}")
run_convert(FALSE "${escaped_bin}" "${unicode_round_trip}")
file(READ "${unicode_round_trip}" actual)
if(NOT actual STREQUAL unicode_snapshot)
    message(FATAL_ERROR "Unexpected round trip through Unicode paths in ${run_dir}")
endif()

set(invalid_bytes "${run_dir}/invalid-bytes.json")
foreach(value IN ITEMS [=[{"bytes":""}]=] [=[{"bytes":"abc"}]=] [=[{"bytes":"0g"}]=]
                       [=[{"bytes":"00\u0000f"}]=] [=[{"bytes":"00","other":true}]=])
    file(WRITE "${invalid_bytes}" "{\"format\":1,\"default_id\":\"bad\",\"groups\":{\"app\":{\"blob\":{\"explicit\":${value}}}}}")
    expect_no_output("${invalid_bytes}")
endforeach()
string(REPLACE "\"format\":1" "\"format\":2" wrong_version "${bytes_snapshot}")
file(WRITE "${invalid_bytes}" "${wrong_version}")
expect_no_output("${invalid_bytes}")

set(invalid_json "${run_dir}/invalid.json")
foreach(snapshot IN ITEMS
    [=[{"format":99,"default_id":"invalid","groups":{}}]=]
    [=[{"format":1.0000000000000000001,"default_id":"invalid","groups":{}}]=]
    [=[{"format":1,"default_id":"duplicate","default\u005fid":"invalid","groups":{}}]=]
    [=[{"format":1,"default_id":"duplicate","groups":{"app":{},"other":{},"\u0061pp":{}}}]=]
    [=[{"format":1,"default_id":"duplicate","groups":{"app":{"key":{"default":true},"other":{"threshold":0},"\u006bey":{"explicit":false}}}}]=]
    [=[{"format":1,"default_id":"duplicate","groups":{"app":{"key":{"threshold":0,"thres\u0068old":0}}}}]=]
    [=[{"format":1,"default_id":"invalid","groups":{"app\u0000":{"key":{"threshold":0}}}}]=]
    [=[{"format":1,"default_id":"invalid","groups":{"app":{"key":{"threshold":4294967296}}}}]=]
    [=[{"format":1,"default_id":"invalid","groups":{"app":{"key":{"threshold":4294967295.0000001}}}}]=]
    [=[{"format":1,"default_id":"invalid","groups":{"app":{"key":{"threshold":1e-9999}}}}]=]
    [=[{"format":1,"default_id":"invalid","groups":{"app":{"key":{"explicit":1e999}}}}]=]
    [=[{"format":1,"default_id":"invalid","groups":{"app":{"key":{"explicit":"\uD83D"}}}}]=]
)
    file(WRITE "${invalid_json}" "${snapshot}")
    expect_no_output("${invalid_json}")
endforeach()
set(invalid_binary "${run_dir}/invalid.bin")
file(WRITE "${invalid_binary}" "not a binary snapshot")
expect_no_output("${invalid_binary}")

# A valid JSON value can be too large for the binary format's 16-bit string length.
set(oversized "${run_dir}/unrepresentable.json")
string(REPEAT "x" 65536 text)
file(WRITE "${oversized}" "{\"format\":1,\"default_id\":\"sample-defaults\",\"groups\":{\"app\":{\"long\":{\"explicit\":\"${text}\"}}}}")
expect_no_output("${oversized}")

set(suffix_input "${run_dir}/snapshot.txt")
configure_file("${input}" "${suffix_input}" COPYONLY)
expect_no_output("${suffix_input}")

set(omitted "${run_dir}/omitted.json")
file(WRITE "${omitted}" "{\"format\":1,\"default_id\":\"factory\",\"groups\":{\"${text}\":{},\"app\":{\"${text}\":{\"threshold\":0}}}}")
run_convert(TRUE "${omitted}")
run_convert(TRUE "${run_dir}/omitted.bin" "${run_dir}/omitted result.json")
file(READ "${run_dir}/omitted result.json" actual)
if(NOT actual STREQUAL [=[{"format":1,"default_id":"factory","groups":{}}]=])
    message(FATAL_ERROR "Unexpected records after omitting empty groups and zero thresholds")
endif()

set(existing "${run_dir}/existing output")
file(WRITE "${existing}" "do not overwrite\n")
file(SHA256 "${existing}" expected_hash)
run_convert(FALSE "${input}" "${existing}")
file(SHA256 "${existing}" actual_hash)
if(NOT "${actual_hash}" STREQUAL "${expected_hash}")
    message(FATAL_ERROR "json-to-bin modified ${existing}")
endif()
run_convert(FALSE "${binary}" "${existing}")
file(SHA256 "${existing}" actual_hash)
if(NOT "${actual_hash}" STREQUAL "${expected_hash}")
    message(FATAL_ERROR "bin-to-json modified ${existing}")
endif()

file(REMOVE_RECURSE "${run_dir}")
