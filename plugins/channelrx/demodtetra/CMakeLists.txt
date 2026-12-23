project(demodtetra)

set(demodtetra_SOURCES
    tetrademod.cpp
    tetrademodbaseband.cpp
    tetrademodmodem.cpp
    tetrademodplugin.cpp
    tetrademodsettings.cpp
    tetrademodsink.cpp
    tetrademodwebapiadapter.cpp
)

set(demodtetra_HEADERS
    tetrademod.h
    tetrademodbaseband.h
    tetrademodmodem.h
    tetrademodplugin.h
    tetrademodsettings.h
    tetrademodsink.h
    tetrademodwebapiadapter.h
)

include_directories(
    ${CMAKE_SOURCE_DIR}/exports
    ${CMAKE_SOURCE_DIR}/sdrbase
    ${CMAKE_SOURCE_DIR}/swagger/sdrangel/code/qt5/client
    ${LIBTETRA_INCLUDE_DIR}
    ${OPENACELP_INCLUDE_DIR}
)

if(NOT SERVER_MODE)
    set(demodtetra_SOURCES
        ${demodtetra_SOURCES}
        tetrademodgui.cpp
        tetrademodgui.ui
    )
    set(demodtetra_HEADERS
        ${demodtetra_HEADERS}
        tetrademodgui.h
    )
    set(TARGET_NAME ${PLUGINS_PREFIX}demodtetra)
    set(TARGET_LIB "Qt::Widgets")
    set(TARGET_LIB_GUI "sdrgui")
    set(INSTALL_FOLDER ${INSTALL_PLUGINS_DIR})
else()
    set(TARGET_NAME ${PLUGINSSRV_PREFIX}demodtetrasrv)
    set(TARGET_LIB "")
    set(TARGET_LIB_GUI "")
    set(INSTALL_FOLDER ${INSTALL_PLUGINSSRV_DIR})
endif()

if(NOT Qt6_FOUND)
    add_library(${TARGET_NAME} SHARED
        ${demodtetra_SOURCES}
    )
else()
    qt_add_plugin(${TARGET_NAME} CLASS_NAME TetraDemodPlugin)
    target_sources(${TARGET_NAME} PRIVATE
        ${demodtetra_SOURCES}
    )
endif()

if(NOT BUILD_SHARED_LIBS)
    set_property(GLOBAL APPEND PROPERTY STATIC_PLUGINS_PROPERTY ${TARGET_NAME})
endif()

target_link_libraries(${TARGET_NAME}
    Qt::Core
    ${TARGET_LIB}
    sdrbase
    ${TARGET_LIB_GUI}
    swagger
    ${LIBTETRA_LIBRARIES}
    ${OPENACELP_LIBRARIES}
)

if (LIBTETRA_DEPENDS)
    add_dependencies(${TARGET_NAME} ${LIBTETRA_DEPENDS})
endif()
if (OPENACELP_DEPENDS)
    add_dependencies(${TARGET_NAME} ${OPENACELP_DEPENDS})
endif()

install(TARGETS ${TARGET_NAME} DESTINATION ${INSTALL_FOLDER})

# Install debug symbols
if (WIN32)
    install(FILES $<TARGET_PROPERTY:${TARGET_NAME},RUNTIME_OUTPUT_DIRECTORY>/${TARGET_NAME}stripped.pdb CONFIGURATIONS Release DESTINATION ${INSTALL_FOLDER} RENAME ${TARGET_NAME}.pdb )
    install(FILES $<TARGET_PDB_FILE:${TARGET_NAME}> CONFIGURATIONS Debug RelWithDebInfo DESTINATION ${INSTALL_FOLDER} )
endif()
