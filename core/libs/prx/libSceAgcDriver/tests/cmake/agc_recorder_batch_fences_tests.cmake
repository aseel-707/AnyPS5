add_test_executable(agc_recorder_batch_fences_tests EXCLUDE_FROM_ALL tests/RecorderBatchFences.cpp)
target_include_directories(agc_recorder_batch_fences_tests PRIVATE ${LIBS_INCLUDE_DIR} $<TARGET_PROPERTY:shader_recompiler_agc_driver,INTERFACE_INCLUDE_DIRECTORIES> ${CMAKE_SOURCE_DIR}/core/shader/recompiler ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR})
target_link_libraries(agc_recorder_batch_fences_tests PRIVATE libSceAgcDriver libc)
set_target_properties(agc_recorder_batch_fences_tests PROPERTIES CXX_EXTENSIONS OFF)
configure_windows_unwind(agc_recorder_batch_fences_tests)

if(BUILD_TESTING)
    set_target_properties(agc_recorder_batch_fences_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_recorder_batch_fences COMMAND agc_recorder_batch_fences_tests)
    add_test(NAME agc_wait_refusal_order COMMAND agc_recorder_batch_fences_tests --wait-refusal-order)
    set_tests_properties(agc_wait_refusal_order PROPERTIES ENVIRONMENT_MODIFICATION
        "APS5_NO_PAUSE_SPIN=set:1;APS5_PROFILE_DRAW=set:1;APS5_POLL_TRY_EACH=set:1;APS5_WAIT_LOCK=unset:;APS5_POLL_REAP=unset:;APS5_NO_LABEL_SHORTCUT=unset:;APS5_NO_WAIT_OVERLAP_SUBMIT=unset:;APS5_NO_QUEUED_DRAW_READ_ORDER=unset:;APS5_LABEL_TRUST_LATE=unset:;APS5_COUNT_ALL_COMPLETION_LABELS=unset:;APS5_LABEL_STORE_ALWAYS=unset:")
    if(WIN32)
        set_property(TEST agc_recorder_batch_fences agc_wait_refusal_order APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endif()
endif()
