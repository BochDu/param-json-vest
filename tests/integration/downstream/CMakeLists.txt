# Consume PJV from a separate project and check that only its public interface is needed.
cmake_minimum_required(VERSION 3.16)
project(pjv_downstream LANGUAGES C)

enable_testing()
get_filename_component(pjv_source "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(PJV_ENABLE_LOCKING "${PJV_DOWNSTREAM_FEATURES}")
set(PJV_ENABLE_SNAPSHOT_CONVERSION "${PJV_DOWNSTREAM_FEATURES}")
add_subdirectory("${pjv_source}" pjv)

if(NOT COMMAND pjv_use_allocator)
    message(FATAL_ERROR "A default source consumer must be able to configure a library allocator")
endif()

foreach(target IN ITEMS pjv_convert pjv_tests pjv_bench pjv_demo pjv_sync_native pjv_posix_storage)
    if(TARGET ${target})
        message(FATAL_ERROR "A default source consumer must not build ${target}")
    endif()
endforeach()

set(expected_headers "${pjv_source}/include")
if(PJV_DOWNSTREAM_FEATURES)
    list(APPEND expected_headers "${pjv_source}/include/convert")
endif()
get_target_property(published_headers pjv::pjv INTERFACE_INCLUDE_DIRECTORIES)
if(NOT published_headers STREQUAL expected_headers)
    message(FATAL_ERROR "Unexpected public include paths: ${published_headers}")
endif()
get_target_property(pjv_sources pjv::pjv SOURCES)
if(NOT PJV_DOWNSTREAM_FEATURES AND pjv_sources MATCHES "parson|src/convert/")
    message(FATAL_ERROR "Core-only consumers must not compile snapshot conversion or Parson")
endif()

add_executable(pjv_downstream_c "${pjv_source}/examples/demo.c")
target_link_libraries(pjv_downstream_c PRIVATE pjv::pjv)
add_test(NAME downstream.c COMMAND "${CMAKE_COMMAND}"
    "-DPJV_COMMAND=$<TARGET_FILE:pjv_downstream_c>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/../test_demo.cmake"
)

option(PJV_TEST_REQUIRE_CXX "Require a C++ compiler for this consumer" OFF)
include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
    enable_language(CXX)
    add_executable(pjv_downstream_cpp consumer.cpp)
    target_compile_features(pjv_downstream_cpp PRIVATE cxx_std_17)
    set_target_properties(pjv_downstream_cpp PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_definitions(pjv_downstream_cpp PRIVATE
        "PJV_EXPECT_FEATURES=$<BOOL:${PJV_DOWNSTREAM_FEATURES}>"
    )
    target_link_libraries(pjv_downstream_cpp PRIVATE pjv::pjv)
    add_test(NAME downstream.cpp COMMAND pjv_downstream_cpp)
elseif(PJV_TEST_REQUIRE_CXX)
    message(FATAL_ERROR "PJV_TEST_REQUIRE_CXX is enabled, but no C++ compiler was found")
endif()
