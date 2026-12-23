if(WIN32)
    add_test_executable(guest_pthread_forward_abi_tests
        ${LIBS_INCLUDE_DIR}/tests/GuestPthreadForwardAbi.cpp
        ${LIBS_INCLUDE_DIR}/tests/GuestPthreadForwardAbiLegacy.cpp)
    target_include_directories(guest_pthread_forward_abi_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_pthread_forward_abi_tests PRIVATE libc)
    configure_windows_unwind(guest_pthread_forward_abi_tests)
    foreach(mode IN ITEMS modern legacy)
        add_test(NAME guest_pthread_forward_abi_${mode} COMMAND guest_pthread_forward_abi_tests ${mode})
        set_tests_properties(guest_pthread_forward_abi_${mode} PROPERTIES TIMEOUT 10
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endforeach()
    set_property(TEST guest_pthread_forward_abi_modern APPEND PROPERTY ENVIRONMENT_MODIFICATION "APS5_PTHREAD_LEGACY_FORWARDS=unset:")
    set_tests_properties(guest_pthread_forward_abi_legacy PROPERTIES ENVIRONMENT "APS5_PTHREAD_LEGACY_FORWARDS=1")
endif()
