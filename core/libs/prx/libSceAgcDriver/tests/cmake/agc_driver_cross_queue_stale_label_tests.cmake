add_test_executable(agc_driver_cross_queue_stale_label_tests EXCLUDE_FROM_ALL tests/CrossQueueStaleLabel.cpp)
target_include_directories(agc_driver_cross_queue_stale_label_tests PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(agc_driver_cross_queue_stale_label_tests PRIVATE libSceAgcDriver libkernel libc)
set_target_properties(agc_driver_cross_queue_stale_label_tests PROPERTIES CXX_EXTENSIONS OFF)
configure_windows_unwind(agc_driver_cross_queue_stale_label_tests)

if(BUILD_TESTING)
    set_target_properties(agc_driver_cross_queue_stale_label_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_driver_cross_queue_stale_label COMMAND agc_driver_cross_queue_stale_label_tests)
    set_tests_properties(agc_driver_cross_queue_stale_label PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1"
            TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    if(WIN32)
        set_tests_properties(agc_driver_cross_queue_stale_label PROPERTIES ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endif()
endif()
