# Build the PJV regression tests, independent consumer checks, and optional benchmarks.
include_directories("${CMAKE_CURRENT_SOURCE_DIR}")

if(PJV_BUILD_BENCHMARKS)
    pjv_add_library(pjv_benchmark_lib)
    pjv_use_allocator(pjv_benchmark_lib "${CMAKE_CURRENT_SOURCE_DIR}/core/test_allocator.h")
    add_executable(pjv_bench benchmarks/bench_pjv.c)
    target_link_libraries(pjv_bench PRIVATE pjv_benchmark_lib)
endif()

if(NOT PJV_BUILD_TESTS)
    return()
endif()

function(pjv_add_test name label)
    add_test(NAME "pjv.${name}" COMMAND ${ARGN})
    set_tests_properties("pjv.${name}" PROPERTIES LABELS "${label}" TIMEOUT 60)
endfunction()

# Core behavior, portability, and schema validation
set(pjv_behavior_groups api validation updates snapshots binary)

add_executable(pjv_tests core/test_pjv.c)
target_link_libraries(pjv_tests PRIVATE pjv::pjv)
foreach(group IN LISTS pjv_behavior_groups)
    pjv_add_test("behavior.${group}" core pjv_tests "${group}")
endforeach()

pjv_add_library(pjv_portability_tests_lib)
pjv_configure_device_conversion(pjv_portability_tests_lib)
pjv_use_allocator(pjv_portability_tests_lib "${CMAKE_CURRENT_SOURCE_DIR}/core/test_allocator.h")
add_executable(pjv_portability_tests core/test_portability.c)
target_link_libraries(pjv_portability_tests PRIVATE pjv_portability_tests_lib)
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

# Integration tests
if(NOT CMAKE_CROSSCOMPILING)
    option(PJV_TEST_REQUIRE_CXX "Require the downstream C++ consumer in native tests" OFF)
    set(pjv_downstream_generator --build-generator "${CMAKE_GENERATOR}")
    if(CMAKE_GENERATOR_PLATFORM)
        list(APPEND pjv_downstream_generator --build-generator-platform "${CMAKE_GENERATOR_PLATFORM}")
    endif()
    if(CMAKE_GENERATOR_TOOLSET)
        list(APPEND pjv_downstream_generator --build-generator-toolset "${CMAKE_GENERATOR_TOOLSET}")
    endif()
    if(CMAKE_MAKE_PROGRAM)
        list(APPEND pjv_downstream_generator --build-makeprogram "${CMAKE_MAKE_PROGRAM}")
    endif()
    set(pjv_downstream_options "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
    foreach(option IN ITEMS CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR_INSTANCE)
        if(${option})
            list(APPEND pjv_downstream_options "-D${option}=${${option}}")
        endif()
    endforeach()
    set(pjv_downstream_config "$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,Release>")
    foreach(features IN ITEMS OFF ON)
        string(TOLOWER "${features}" mode)
        pjv_add_test("downstream.${mode}" integration "${CMAKE_CTEST_COMMAND}"
            -C "${pjv_downstream_config}"
            --build-and-test "${CMAKE_CURRENT_SOURCE_DIR}/integration/downstream"
                "${CMAKE_CURRENT_BINARY_DIR}/downstream-${mode}"
            ${pjv_downstream_generator}
            --build-options ${pjv_downstream_options} "-DPJV_DOWNSTREAM_FEATURES=${features}"
                "-DPJV_TEST_REQUIRE_CXX=${PJV_TEST_REQUIRE_CXX}"
            --test-command "${CMAKE_CTEST_COMMAND}" -C "${pjv_downstream_config}" --output-on-failure
        )
        set_tests_properties("pjv.downstream.${mode}" PROPERTIES TIMEOUT 180)
    endforeach()
endif()

add_executable(pjv_sync_tests integration/test_sync.c)
target_link_libraries(pjv_sync_tests PRIVATE pjv::pjv)
pjv_add_test(sync integration pjv_sync_tests)
if(pjv_locking AND (WIN32 OR UNIX) AND (NOT CMAKE_CROSSCOMPILING OR CMAKE_CROSSCOMPILING_EMULATOR))
    if(NOT TARGET pjv_sync_native)
        add_subdirectory("${pjv_root}/examples/sync" native-sync)
    endif()
    target_sources(pjv_sync_tests PRIVATE integration/pjv_sync_native_event.c)
    target_compile_definitions(pjv_sync_tests PRIVATE PJV_TEST_SYNC_NATIVE=1)
    target_link_libraries(pjv_sync_tests PRIVATE pjv_sync_native)
    pjv_add_test(sync_native integration pjv_sync_tests --native)
endif()

if(UNIX)
    set(pjv_posix_storage_dir "${pjv_root}/examples/storage")
    add_library(pjv_posix_storage STATIC "${pjv_posix_storage_dir}/posix_storage.c")
    target_include_directories(pjv_posix_storage PUBLIC "${pjv_posix_storage_dir}")
    target_link_libraries(pjv_posix_storage PUBLIC pjv::pjv)

    add_executable(pjv_posix_storage_tests integration/test_posix_storage.c)
    target_link_libraries(pjv_posix_storage_tests PRIVATE pjv_posix_storage)
    pjv_add_test(posix_storage integration pjv_posix_storage_tests)
endif()

if(TARGET pjv_bench)
    pjv_add_test(benchmark_smoke integration pjv_bench --smoke)
    pjv_add_test(benchmark_commit_smoke integration pjv_bench --commit-only --smoke)
endif()

function(pjv_add_integration_script name target)
    set(command "$<TARGET_FILE:${target}>")
    if(CMAKE_CROSSCOMPILING)
        get_target_property(emulator ${target} CROSSCOMPILING_EMULATOR)
        if(emulator)
            list(PREPEND command ${emulator})
        endif()
    endif()
    string(REPLACE ";" "\\;" command "${command}")
    pjv_add_test("${name}" integration "${CMAKE_COMMAND}"
        "-DPJV_COMMAND=${command}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_${name}.cmake"
    )
endfunction()

if(TARGET pjv_convert)
    pjv_add_integration_script(convert pjv_convert)
endif()

if(TARGET pjv_demo)
    pjv_add_integration_script(demo pjv_demo)
endif()
