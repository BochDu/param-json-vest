if(PJV_BUILD_BENCHMARKS)
    add_executable(pjv_bench bench_pjv.c)
    target_link_libraries(pjv_bench PRIVATE pjv::pjv)
endif()

if(NOT PJV_BUILD_TESTS)
    return()
endif()

function(pjv_add_test name label)
    add_test(NAME "pjv.${name}" COMMAND ${ARGN})
    set_tests_properties("pjv.${name}" PROPERTIES LABELS "${label}" TIMEOUT 60)
endfunction()

add_executable(pjv_tests test_pjv.c)
target_link_libraries(pjv_tests PRIVATE pjv::pjv)
if(PJV_REQUIRE_RELEASE_READ)
    target_compile_definitions(pjv_tests PRIVATE PJV_REQUIRE_RELEASE_READ=1)
endif()
foreach(group IN ITEMS api validation updates snapshots)
    pjv_add_test("behavior.${group}" core pjv_tests "${group}")
endforeach()

pjv_add_library(pjv_portability_tests_lib)
pjv_use_allocator(pjv_portability_tests_lib "${CMAKE_CURRENT_SOURCE_DIR}/test_allocator.h")
target_compile_definitions(pjv_portability_tests_lib PRIVATE PJV_REQUIRE_RELEASE_READ=1)
add_executable(pjv_portability_tests test_portability.c)
target_link_libraries(pjv_portability_tests PRIVATE pjv_portability_tests_lib)
if(pjv_parson_target STREQUAL "")
    target_sources(pjv_portability_tests PRIVATE "${pjv_source_dir}/third_party/parson/parson.c")
    target_include_directories(pjv_portability_tests PRIVATE "${pjv_source_dir}/third_party/parson")
else()
    pjv_link_external_parson(pjv_portability_tests)
endif()
if(MSVC)
    target_compile_definitions(pjv_portability_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
pjv_add_test(portability core pjv_portability_tests)

add_executable(pjv_schema_tests test_schema.c test_schema_def.c)
target_link_libraries(pjv_schema_tests PRIVATE pjv::pjv)
pjv_add_test(schema core pjv_schema_tests)

add_library(pjv_schema_unknown_key OBJECT EXCLUDE_FROM_ALL test_schema.c)
target_link_libraries(pjv_schema_unknown_key PRIVATE pjv::pjv)
target_compile_definitions(pjv_schema_unknown_key PRIVATE PJV_TEST_UNKNOWN_KEY=1)
pjv_add_test(schema_unknown_key core "${CMAKE_COMMAND}"
    "-DPJV_BUILD_DIR=${CMAKE_BINARY_DIR}"
    "-DPJV_CONFIG=$<CONFIG>"
    "-DPJV_TARGET=pjv_schema_unknown_key"
    "-DPJV_EXPECTED_ERROR=pjv_schema_index_pjv_schema_file_test_schema__control__no_such_schema_row"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/test_compile_failure.cmake"
)
set_tests_properties(pjv.schema_unknown_key PROPERTIES RUN_SERIAL TRUE)

pjv_add_test(parson_port tools "${CMAKE_COMMAND}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/test_parson_port.cmake"
)

find_package(Python3 3.7 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    pjv_add_test(defaults_cli tools "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_defaults.py")
    set(defaults_generator "${pjv_source_dir}/tools/pjv_defaults.py")
    set(defaults_fixture "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/defaults.json")
    set(defaults_header "${CMAKE_CURRENT_BINARY_DIR}/generated_defaults.h")
    add_custom_command(OUTPUT "${defaults_header}"
        COMMAND "${Python3_EXECUTABLE}" "${defaults_generator}" "${defaults_fixture}" "${defaults_header}"
        DEPENDS "${defaults_generator}" "${defaults_fixture}"
        VERBATIM
    )
    add_executable(pjv_generated_defaults_tests test_generated_defaults.c "${defaults_header}")
    target_include_directories(pjv_generated_defaults_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(pjv_generated_defaults_tests PRIVATE pjv::pjv)
    pjv_add_test(generated_defaults tools pjv_generated_defaults_tests)
else()
    message(STATUS "Python 3.7+ not found; skipping defaults generator tests")
endif()

if(UNIX)
    set(posix_storage_dir "${pjv_source_dir}/examples/storage")
    add_executable(pjv_posix_storage_tests test_posix_storage.c "${posix_storage_dir}/posix_storage.c")
    target_include_directories(pjv_posix_storage_tests PRIVATE "${posix_storage_dir}")
    target_link_libraries(pjv_posix_storage_tests PRIVATE pjv::pjv)
    pjv_add_test(posix_storage integration pjv_posix_storage_tests)
endif()

if(TARGET pjv_bench)
    pjv_add_test(benchmark_smoke integration pjv_bench --smoke)
endif()

if(TARGET pjv_demo)
    pjv_add_test(demo integration "${CMAKE_COMMAND}"
        "-DPJV_DEMO=$<TARGET_FILE:pjv_demo>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/test_demo.cmake"
    )
endif()
