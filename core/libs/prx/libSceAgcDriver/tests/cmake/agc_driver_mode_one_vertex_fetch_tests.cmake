if(ANYPS5_AGC_EXECUTION_TESTS AND NOT "ModeOneVertexFetch" IN_LIST ANYPS5_AGC_EXECUTION_TESTS)
    return()
endif()
set(modeOneFetchVert ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/ModeOneVertexFetch.vert)
set(modeOneFetchSpv ${agcTestShaderGeneratedRoot}/ModeOneVertexFetch.spv)
set(modeOneFetchHeader ${agcTestShaderGeneratedRoot}/ModeOneVertexFetch_spv.h)
add_custom_command(
        OUTPUT "${modeOneFetchHeader}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${agcTestShaderGeneratedRoot}"
        COMMAND "$<TARGET_FILE:glslang-standalone>" -V --target-env vulkan1.1 -o "${modeOneFetchSpv}" "${modeOneFetchVert}"
        COMMAND ${CMAKE_COMMAND} -DINPUT=${modeOneFetchSpv} -DOUTPUT=${modeOneFetchHeader}
        -DSYMBOL=MODE_ONE_VERTEX_FETCH_SPV -P "${CMAKE_CURRENT_SOURCE_DIR}/embed_spirv.cmake"
        DEPENDS "${modeOneFetchVert}" glslang-standalone
        VERBATIM
)
target_sources(agc_driver_mode_one_vertex_fetch_tests PRIVATE "${modeOneFetchHeader}")
target_include_directories(agc_driver_mode_one_vertex_fetch_tests PRIVATE "${agcTestShaderGeneratedRoot}")
if(CMAKE_DL_LIBS)
    target_link_libraries(agc_driver_mode_one_vertex_fetch_tests PRIVATE ${CMAKE_DL_LIBS})
endif()
