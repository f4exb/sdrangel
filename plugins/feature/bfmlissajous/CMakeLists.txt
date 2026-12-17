project(bfmlissajous)

set(bfmlissajous_SOURCES
    bfmlissajous.cpp
    bfmlissajoussettings.cpp
    bfmlissajousplugin.cpp
    bfmlissajouswebapiadapter.cpp
)

set(bfmlissajous_HEADERS
    bfmlissajous.h
    bfmlissajoussettings.h
    bfmlissajousplugin.h
    bfmlissajouswebapiadapter.h
)

if(NOT SERVER_MODE)
    set(bfmlissajous_SOURCES
        ${bfmlissajous_SOURCES}
        bfmlissajousgui.cpp
    )
    set(bfmlissajous_HEADERS
        ${bfmlissajous_HEADERS}
        bfmlissajousgui.h
    )

    set(TARGET_NAME ${PLUGINS_PREFIX}featurebfmlissajous)
    set(TARGET_LIB Qt::Widgets Qt::OpenGL Qt::OpenGLWidgets)
    set(TARGET_LIB_GUI "sdrgui")
    set(INSTALL_FOLDER ${INSTALL_PLUGINS_DIR})
else()
    set(TARGET_NAME ${PLUGINSSRV_PREFIX}featurebfmlissajoussrv)
    set(TARGET_LIB "")
    set(TARGET_LIB_GUI "")
    set(INSTALL_FOLDER ${INSTALL_PLUGINSSRV_DIR})
endif()

if(NOT Qt6_FOUND)
    add_library(${TARGET_NAME} ${bfmlissajous_SOURCES})
else()
    qt_add_plugin(${TARGET_NAME} CLASS_NAME BFMLissajousPlugin)
    target_sources(${TARGET_NAME} PRIVATE ${bfmlissajous_SOURCES})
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
