if(BUILD_TESTING)
    add_test(NAME agc_driver_storage_digest_copy_no_import COMMAND agc_driver_storage_digest_copy_tests cpu)
    set_tests_properties(agc_driver_storage_digest_copy_no_import PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    if(WIN32)
        set_tests_properties(agc_driver_storage_digest_copy_no_import PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endif()
endif()
