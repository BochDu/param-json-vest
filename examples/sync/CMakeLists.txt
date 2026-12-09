# Build the native mutex adapter shared by the demo and integration tests.
add_library(pjv_sync_native STATIC pjv_sync_native.c)
target_include_directories(pjv_sync_native PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(pjv_sync_native PUBLIC pjv::pjv)
if(NOT WIN32)
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
    target_link_libraries(pjv_sync_native PUBLIC Threads::Threads)
endif()
