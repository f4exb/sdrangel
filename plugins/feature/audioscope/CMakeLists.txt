project(audioscope)

set(audioscope_SOURCES
    audioscope.cpp
    audioscopesettings.cpp
    audioscopeplugin.cpp
    audioscopewebapiadapter.cpp
)

set(audioscope_HEADERS
    audioscope.h
    audioscopesettings.h
    audioscopeplugin.h
    audioscopewebapiadapter.h
)

if(NOT SERVER_MODE)
    set(audioscope_SOURCES
        ${audioscope_SOURCES}
        audioscopegui.cpp
    )
    set(audioscope_HEADERS
        ${audioscope_HEADERS}
        audioscopegui.h
    )

    set(TARGET_NAME ${PLUGINS_PREFIX}featureaudioscope)
    set(TARGET_LIB Qt::Widgets Qt::OpenGL Qt::OpenGLWidgets)
    set(TARGET_LIB_GUI "sdrgui")
    set(INSTALL_FOLDER ${INSTALL_PLUGINS_DIR})
else()
    set(TARGET_NAME ${PLUGINSSRV_PREFIX}featureaudioscopesrv)
    set(TARGET_LIB "")
    set(TARGET_LIB_GUI "")
    set(INSTALL_FOLDER ${INSTALL_PLUGINSSRV_DIR})
endif()

if(NOT Qt6_FOUND)
    add_library(${TARGET_NAME} ${audioscope_SOURCES})
else()
    qt_add_plugin(${TARGET_NAME} CLASS_NAME AudioScopePlugin)
    target_sources(${TARGET_NAME} PRIVATE ${audioscope_SOURCES})
endif()

if(NOT BUILD_SHARED_LIBS)
    set_property(GLOBAL APPEND PROPERTY STATIC_PLUGINS_PROPERTY ${TARGET_NAME})
endif()

target_link_libraries(${TARGET_NAME} PRIVATE
    Qt::Core
    ${TARGET_LIB}
    sdrbase
    ${TARGET_LIB_GUI}
)

install(TARGETS ${TARGET_NAME} DESTINATION ${INSTALL_FOLDER})

if (WIN32)
    install(FILES $<TARGET_PDB_FILE:${TARGET_NAME}> CONFIGURATIONS Debug RelWithDebInfo DESTINATION ${INSTALL_FOLDER})
endif()
