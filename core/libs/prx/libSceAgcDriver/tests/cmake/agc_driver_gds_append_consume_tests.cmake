if(BUILD_TESTING)
    add_test(NAME agc_driver_gds_append_consume_no_turns COMMAND agc_driver_gds_append_consume_tests --no-turns)
    set_tests_properties(agc_driver_gds_append_consume_no_turns PROPERTIES TIMEOUT 30 ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_NO_ORDERED_TURNS=1" SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    if(WIN32)
        set_tests_properties(agc_driver_gds_append_consume_no_turns PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endif()
endif()
