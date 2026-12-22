add_test_executable(agc_memory_budget_tests tests/MemoryBudget.cpp)
target_include_directories(agc_memory_budget_tests PRIVATE
        ${LIBS_INCLUDE_DIR}
        $<TARGET_PROPERTY:shader_recompiler_agc_driver,INTERFACE_INCLUDE_DIRECTORIES>
        ${CMAKE_SOURCE_DIR}/core/shader/recompiler
        ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
        ${ANYPS5_SPIRV_HEADERS_INCLUDE_DIR}
)
target_link_libraries(agc_memory_budget_tests PRIVATE libSceAgcDriver libc)
set_target_properties(agc_memory_budget_tests PROPERTIES CXX_EXTENSIONS OFF)
configure_windows_unwind(agc_memory_budget_tests)

set(agcMemoryBudgetEnvironment
        "APS5_TEXTURE_CACHE_MIB=unset:" "APS5_TEXTURE_BUDGET_DEMAND=set:0" "APS5_STAGING_POOL_MIB=unset:" "APS5_UNIT_SHADOW_MIB=unset:" "APS5_COMMIT_RESERVE_MIB=set:0")
if(WIN32)
    list(APPEND agcMemoryBudgetEnvironment "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
endif()

add_test(NAME agc_memory_budget COMMAND agc_memory_budget_tests)
set_tests_properties(agc_memory_budget PROPERTIES TIMEOUT 30
        ENVIRONMENT_MODIFICATION "${agcMemoryBudgetEnvironment};APS5_DEVICE_LOCAL_BUDGET_MIB=unset:")

foreach(agcBudgetCase IN ITEMS "unset|unset:|off" "zero|set:0|off" "7110|set:7110|7110" "above|set:65536|65536" "huge|set:99999999999999999999|max" "invalid|set:7110MiB|off")
    string(REPLACE "|" ";" agcBudgetFields "${agcBudgetCase}")
    list(GET agcBudgetFields 0 agcBudgetName)
    list(GET agcBudgetFields 1 agcBudgetValue)
    list(GET agcBudgetFields 2 agcBudgetExpected)
    add_test(NAME agc_memory_budget_${agcBudgetName} COMMAND agc_memory_budget_tests --environment ${agcBudgetExpected})
    set_tests_properties(agc_memory_budget_${agcBudgetName} PROPERTIES TIMEOUT 30
            ENVIRONMENT_MODIFICATION "${agcMemoryBudgetEnvironment};APS5_DEVICE_LOCAL_BUDGET_MIB=${agcBudgetValue}")
    if(agcBudgetName STREQUAL "invalid")
        set_tests_properties(agc_memory_budget_${agcBudgetName} PROPERTIES
                PASS_REGULAR_EXPRESSION "APS5_DEVICE_LOCAL_BUDGET_MIB=7110MiB is not a whole number of MiB.*tests passed for off"
                FAIL_REGULAR_EXPRESSION "FAILED:")
    else()
        set_tests_properties(agc_memory_budget_${agcBudgetName} PROPERTIES FAIL_REGULAR_EXPRESSION "FAILED:;not a whole number")
    endif()
endforeach()

foreach(agcCommitCase IN ITEMS "default|unset:|2048" "off|set:0|off" "3072|set:3072|3072")
    string(REPLACE "|" ";" agcCommitFields "${agcCommitCase}")
    list(GET agcCommitFields 0 agcCommitName)
    list(GET agcCommitFields 1 agcCommitValue)
    list(GET agcCommitFields 2 agcCommitExpected)
    add_test(NAME agc_memory_budget_commit_${agcCommitName} COMMAND agc_memory_budget_tests --commit ${agcCommitExpected})
    set_tests_properties(agc_memory_budget_commit_${agcCommitName} PROPERTIES TIMEOUT 30
            FAIL_REGULAR_EXPRESSION "FAILED:"
            ENVIRONMENT_MODIFICATION "${agcMemoryBudgetEnvironment};APS5_DEVICE_LOCAL_BUDGET_MIB=unset:;APS5_TEXTURE_BUDGET_DEMAND=unset:;APS5_COMMIT_RESERVE_MIB=${agcCommitValue}")
endforeach()
