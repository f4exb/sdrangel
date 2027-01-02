set(channelrx_start_stop_test channelrx_start_stop_test)
add_executable(${channelrx_start_stop_test} test_start_stop.cpp)
target_include_directories(${channelrx_start_stop_test} PRIVATE
    ${CMAKE_SOURCE_DIR}/exports
    ${CMAKE_SOURCE_DIR}/sdrbase
)
target_link_libraries(${channelrx_start_stop_test} PRIVATE
    Qt::Core
    sdrbase
)

if (SERVER_MODE)
    set(channelrx_plugin_prefix ${PLUGINSSRV_PREFIX})
    set(channelrx_plugin_suffix srv)
else()
    set(channelrx_plugin_prefix ${PLUGINS_PREFIX})
    set(channelrx_plugin_suffix "")
endif()

function(channelrx_add_start_stop_test name label)
    set(plugin_target "${channelrx_plugin_prefix}${name}${channelrx_plugin_suffix}")

    if (NOT TARGET ${plugin_target})
        message(STATUS "Not adding ${label} start/stop test (${plugin_target} was not built)")
        return()
    endif()

    add_test(
        NAME channelrx_${name}_start_stop
        COMMAND ${channelrx_start_stop_test}
            $<TARGET_FILE:${plugin_target}>
            ${label}
            5
            ${ARGN}
    )
    set_tests_properties(channelrx_${name}_start_stop PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 60
    )
    add_dependencies(${channelrx_start_stop_test} ${plugin_target})
endfunction()

add_executable(meshcore_decoder_test test_meshcore_decoder.cpp ../demodmeshcore/meshcoredemoddecoderlora.cpp)
target_include_directories(meshcore_decoder_test PRIVATE
    ${CMAKE_SOURCE_DIR}/exports
    ${CMAKE_SOURCE_DIR}/sdrbase
    ${CMAKE_CURRENT_SOURCE_DIR}/../demodmeshcore
)
target_link_libraries(meshcore_decoder_test PRIVATE
    Qt::Core
)
add_test(NAME meshcore_decoder COMMAND meshcore_decoder_test)

channelrx_add_start_stop_test(demodmeshcore MeshcoreDemod MCDemod: 2)
channelrx_add_start_stop_test(demodmeshtastic MeshtasticDemod Mesh: 2)

set(meshcore_fft_residual_test meshcore_fft_residual_test)
add_executable(${meshcore_fft_residual_test} test_meshcore_fft_residual.cpp)
target_include_directories(${meshcore_fft_residual_test} PRIVATE
    ${CMAKE_SOURCE_DIR}/exports
    ${CMAKE_SOURCE_DIR}/sdrbase
    ${CMAKE_SOURCE_DIR}/plugins/channelrx/demodmeshcore
)
target_link_libraries(${meshcore_fft_residual_test} PRIVATE
    Qt::Core
    sdrbase
)
add_test(NAME meshcore_fft_residual COMMAND ${meshcore_fft_residual_test})

set(meshcore_settings_test meshcore_settings_test)
add_executable(${meshcore_settings_test}
    test_meshcore_settings.cpp
    ${CMAKE_SOURCE_DIR}/plugins/channelrx/demodmeshcore/meshcoredemodsettings.cpp
    ${CMAKE_SOURCE_DIR}/plugins/channeltx/modmeshcore/meshcoremodsettings.cpp
)
target_include_directories(${meshcore_settings_test} PRIVATE
    ${CMAKE_SOURCE_DIR}/exports
    ${CMAKE_SOURCE_DIR}/sdrbase
    ${CMAKE_SOURCE_DIR}/plugins/channelrx/demodmeshcore
    ${CMAKE_SOURCE_DIR}/plugins/channeltx/modmeshcore
)
target_link_libraries(${meshcore_settings_test} PRIVATE
    Qt::Core
    sdrbase
)
add_test(NAME meshcore_settings COMMAND ${meshcore_settings_test})
