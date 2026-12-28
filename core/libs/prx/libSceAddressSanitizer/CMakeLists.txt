add_library(libSceAddressSanitizer SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceAddressSanitizer PRIVATE ${LIBS_INCLUDE_DIR})
configure_windows_unwind(libSceAddressSanitizer)

if(BUILD_TESTING)
    add_test_executable(guest_address_sanitizer_tests ${LIBS_INCLUDE_DIR}/tests/GuestAddressSanitizer.cpp)
    target_include_directories(guest_address_sanitizer_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_address_sanitizer_tests PRIVATE libSceAddressSanitizer libc)
    configure_windows_unwind(guest_address_sanitizer_tests)
    add_test(NAME guest_address_sanitizer COMMAND guest_address_sanitizer_tests)
    if(WIN32)
        set_tests_properties(guest_address_sanitizer PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libSceAddressSanitizer>")
    endif()

    add_test_executable(guest_address_sanitizer_slice2_tests ${LIBS_INCLUDE_DIR}/tests/GuestAddressSanitizerSlice2.cpp)
    target_include_directories(guest_address_sanitizer_slice2_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_address_sanitizer_slice2_tests PRIVATE libSceAddressSanitizer libc)
    configure_windows_unwind(guest_address_sanitizer_slice2_tests)
    add_test(NAME guest_address_sanitizer_slice2 COMMAND guest_address_sanitizer_slice2_tests)
    if(WIN32)
        set_tests_properties(guest_address_sanitizer_slice2 PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libSceAddressSanitizer>")
    endif()

    add_test_executable(guest_address_sanitizer_slice7_tests ${LIBS_INCLUDE_DIR}/tests/GuestAddressSanitizerSlice7.cpp)
    target_include_directories(guest_address_sanitizer_slice7_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_address_sanitizer_slice7_tests PRIVATE libSceAddressSanitizer libc)
    configure_windows_unwind(guest_address_sanitizer_slice7_tests)
    add_test(NAME guest_address_sanitizer_slice7 COMMAND guest_address_sanitizer_slice7_tests)
    set_tests_properties(guest_address_sanitizer_slice7 PROPERTIES TIMEOUT 20)
    if(WIN32)
        set_tests_properties(guest_address_sanitizer_slice7 PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libSceAddressSanitizer>")
    endif()

endif()
