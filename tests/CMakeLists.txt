include_directories("${CMAKE_CURRENT_SOURCE_DIR}")

if(PJV_BUILD_BENCHMARKS)
    add_executable(pjv_bench benchmarks/bench_pjv.c)
    target_link_libraries(pjv_bench PRIVATE pjv::pjv)
endif()

if(NOT PJV_BUILD_TESTS)
    return()
endif()

function(pjv_add_test name label)
    add_test(NAME "pjv.${name}" COMMAND ${ARGN})
    set_tests_properties("pjv.${name}" PROPERTIES LABELS "${label}" TIMEOUT 60)
endfunction()

# Core behavior, portability, and schema validation
set(pjv_behavior_groups api validation updates snapshots)
if(PJV_BINARY_SNAPSHOT)
    list(APPEND pjv_behavior_groups binary)
endif()

add_executable(pjv_tests core/test_pjv.c)
target_link_libraries(pjv_tests PRIVATE pjv::pjv)
if(PJV_REQUIRE_RELEASE_READ)
    target_compile_definitions(pjv_tests PRIVATE PJV_REQUIRE_RELEASE_READ=1)
endif()
foreach(group IN LISTS pjv_behavior_groups)
    pjv_add_test("behavior.${group}" core pjv_tests "${group}")
endforeach()

pjv_add_library(pjv_portability_tests_lib)
pjv_use_allocator(pjv_portability_tests_lib "${CMAKE_CURRENT_SOURCE_DIR}/core/test_allocator.h")
target_compile_definitions(pjv_portability_tests_lib PRIVATE PJV_REQUIRE_RELEASE_READ=1)
add_executable(pjv_portability_tests core/test_portability.c)
target_link_libraries(pjv_portability_tests PRIVATE pjv_portability_tests_lib)
if(NOT PJV_BINARY_SNAPSHOT)
    target_sources(pjv_portability_tests PRIVATE "${pjv_source_dir}/third_party/parson/parson.c")
    target_include_directories(pjv_portability_tests PRIVATE "${pjv_source_dir}/third_party/parson")
    if(MSVC)
        target_compile_definitions(pjv_portability_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endif()
pjv_add_test(portability core pjv_portability_tests)

add_executable(pjv_schema_tests core/test_schema.c core/test_schema_def.c)
target_link_libraries(pjv_schema_tests PRIVATE pjv::pjv)
pjv_add_test(schema core pjv_schema_tests)

add_library(pjv_schema_unknown_key OBJECT EXCLUDE_FROM_ALL core/test_schema.c)
target_link_libraries(pjv_schema_unknown_key PRIVATE pjv::pjv)
target_compile_definitions(pjv_schema_unknown_key PRIVATE PJV_TEST_UNKNOWN_KEY=1)
pjv_add_test(schema_unknown_key core "${CMAKE_COMMAND}"
    "-DPJV_BUILD_DIR=${CMAKE_BINARY_DIR}"
    "-DPJV_CONFIG=$<CONFIG>"
    "-DPJV_TARGET=pjv_schema_unknown_key"
    "-DPJV_EXPECTED_ERROR=pjv_schema_index_pjv_schema_file_test_schema__control__no_such_schema_row"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/core/test_compile_failure.cmake"
)
set_tests_properties(pjv.schema_unknown_key PROPERTIES RUN_SERIAL TRUE)

# Maintenance tools
pjv_add_test(parson_port tools "${CMAKE_COMMAND}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_parson_port.cmake"
)

# Optional integration tests
if(TARGET pjv_posix_storage)
    add_executable(pjv_posix_storage_tests integration/test_posix_storage.c)
    target_link_libraries(pjv_posix_storage_tests PRIVATE pjv_posix_storage)
    pjv_add_test(posix_storage integration pjv_posix_storage_tests)
endif()

if(TARGET pjv_bench)
    pjv_add_test(benchmark_smoke integration pjv_bench --smoke)
endif()

if(TARGET pjv_convert)
    pjv_add_test(convert integration "${CMAKE_COMMAND}"
        "-DPJV_CONVERT=$<TARGET_FILE:pjv_convert>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_convert.cmake"
    )
endif()

if(TARGET pjv_demo)
    pjv_add_test(demo integration "${CMAKE_COMMAND}"
        "-DPJV_DEMO=$<TARGET_FILE:pjv_demo>"
        "-DPJV_SNAPSHOT_EXT=${pjv_snapshot_extension}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_demo.cmake"
    )
endif()
