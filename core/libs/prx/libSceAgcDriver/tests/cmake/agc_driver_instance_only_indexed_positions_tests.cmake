if(ANYPS5_AGC_EXECUTION_TESTS AND NOT "InstanceOnlyIndexedPositions" IN_LIST ANYPS5_AGC_EXECUTION_TESTS)
    return()
endif()
set(instancePositionsVert ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/InstanceOnlyIndexedPositions.vert)
set(instancePositionsSpv ${agcTestShaderGeneratedRoot}/InstanceOnlyIndexedPositions.spv)
set(instancePositionsHeader ${agcTestShaderGeneratedRoot}/InstanceOnlyIndexedPositions_spv.h)
add_custom_command(
        OUTPUT "${instancePositionsHeader}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${agcTestShaderGeneratedRoot}"
        COMMAND "$<TARGET_FILE:glslang-standalone>" -V --target-env vulkan1.1 -o "${instancePositionsSpv}" "${instancePositionsVert}"
        COMMAND ${CMAKE_COMMAND} -DINPUT=${instancePositionsSpv} -DOUTPUT=${instancePositionsHeader}
        -DSYMBOL=INSTANCE_ONLY_INDEXED_POSITIONS_SPV -P "${CMAKE_CURRENT_SOURCE_DIR}/embed_spirv.cmake"
        DEPENDS "${instancePositionsVert}" glslang-standalone
        VERBATIM
)
target_sources(agc_driver_instance_only_indexed_positions_tests PRIVATE "${instancePositionsHeader}")
target_include_directories(agc_driver_instance_only_indexed_positions_tests PRIVATE "${agcTestShaderGeneratedRoot}")
if(CMAKE_DL_LIBS)
    target_link_libraries(agc_driver_instance_only_indexed_positions_tests PRIVATE ${CMAKE_DL_LIBS})
endif()
