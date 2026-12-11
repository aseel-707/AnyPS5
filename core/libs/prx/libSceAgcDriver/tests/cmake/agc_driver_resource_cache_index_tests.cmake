add_test_executable(agc_driver_resource_cache_index_tests EXCLUDE_FROM_ALL tests/ResourceCacheIndex.cpp)
target_include_directories(agc_driver_resource_cache_index_tests PRIVATE
        ${LIBS_INCLUDE_DIR}
        ${CMAKE_SOURCE_DIR}/core/shader/recompiler
        ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
)
target_link_libraries(agc_driver_resource_cache_index_tests PRIVATE
        libSceAgcDriver
        libc
        libkernel
)
set_target_properties(agc_driver_resource_cache_index_tests PROPERTIES CXX_EXTENSIONS OFF)
configure_windows_unwind(agc_driver_resource_cache_index_tests)

if(BUILD_TESTING)
    set_target_properties(agc_driver_resource_cache_index_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_driver_resource_cache_index COMMAND agc_driver_resource_cache_index_tests)
    set_tests_properties(agc_driver_resource_cache_index PROPERTIES TIMEOUT 30)
    if(WIN32)
        set_tests_properties(agc_driver_resource_cache_index PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endif()
endif()
