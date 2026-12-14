project(cellular)

set(cellular_SOURCES
    cellular.cpp
    cellularbook.cpp
    cellularfarend.cpp
    cellularlogfile.cpp
    cellularsettings.cpp
    cellularsmstext.cpp
    cellularworker.cpp
    cellularplugin.cpp
    cellularwebapiadapter.cpp
)

set(cellular_HEADERS
    cellular.h
    cellularbook.h
    cellularfanout.h
    cellularfarend.h
    cellularlogfile.h
    cellularsettings.h
    cellularsmstext.h
    cellularworker.h
    cellularplugin.h
    cellularwebapiadapter.h
)

include_directories(
    ${CMAKE_SOURCE_DIR}/swagger/sdrangel/code/qt5/client
    ${CMAKE_SOURCE_DIR}/modemcellular
    ${CMAKE_SOURCE_DIR}/modemamps
    ${CMAKE_SOURCE_DIR}/modemnmt
    ${CMAKE_SOURCE_DIR}/modemradiopaging
)

if(NOT SERVER_MODE)
    set(cellular_SOURCES
        ${cellular_SOURCES}
        cellularbandstrip.cpp
        cellularchannelgrid.cpp
        cellularcolumns.cpp
        cellulardialplan.cpp
        cellulargui.cpp
        cellularmobiles.cpp
        cellularsip.cpp
        cellularspeech.cpp
    )
    set(cellular_HEADERS
        ${cellular_HEADERS}
        cellularbandstrip.h
        cellularchannelgrid.h
        cellularcolumns.h
        cellulardialplan.h
        cellulargui.h
        cellularmobiles.h
        cellularsip.h
        cellularspeech.h
    )

    set(TARGET_NAME ${PLUGINS_PREFIX}featurecellular)
    set(TARGET_LIB "Qt::Widgets")
    set(TARGET_LIB_GUI "sdrgui")
    set(INSTALL_FOLDER ${INSTALL_PLUGINS_DIR})
else()
    set(TARGET_NAME ${PLUGINSSRV_PREFIX}featurecellularsrv)
    set(TARGET_LIB "")
    set(TARGET_LIB_GUI "")
    set(INSTALL_FOLDER ${INSTALL_PLUGINSSRV_DIR})
endif()

if(NOT Qt6_FOUND)
    add_library(${TARGET_NAME} ${cellular_SOURCES})
else()
    qt_add_plugin(${TARGET_NAME} CLASS_NAME CellularPlugin)
    target_sources(${TARGET_NAME} PRIVATE ${cellular_SOURCES})
endif()

if(NOT BUILD_SHARED_LIBS)
    set_property(GLOBAL APPEND PROPERTY STATIC_PLUGINS_PROPERTY ${TARGET_NAME})
endif()

target_link_libraries(${TARGET_NAME} PRIVATE
    Qt::Core
    ${TARGET_LIB}
    sdrbase
    ${TARGET_LIB_GUI}
    modemcellular
    modemamps
    modemnmt
    modemradiopaging
)

install(TARGETS ${TARGET_NAME} DESTINATION ${INSTALL_FOLDER})

# Install debug symbols
if (WIN32)
    install(FILES $<TARGET_PROPERTY:${TARGET_NAME},RUNTIME_OUTPUT_DIRECTORY>/${TARGET_NAME}stripped.pdb CONFIGURATIONS Release DESTINATION ${INSTALL_FOLDER} RENAME ${TARGET_NAME}.pdb )
    install(FILES $<TARGET_PDB_FILE:${TARGET_NAME}> CONFIGURATIONS Debug RelWithDebInfo DESTINATION ${INSTALL_FOLDER} )
endif()
