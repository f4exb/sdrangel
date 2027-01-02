project(midicontroller)

set(midicontroller_SOURCES
    midicontroller.cpp
    midicontrollersettings.cpp
    midicontrollerplugin.cpp
    midicontrollerwebapiadapter.cpp
)

set(midicontroller_HEADERS
    midicontroller.h
    midicontrollersettings.h
    midicontrollerplugin.h
    midicontrollerwebapiadapter.h
)

include_directories(
    ${CMAKE_SOURCE_DIR}/swagger/sdrangel/code/qt5/client
    ${RTMIDI_INCLUDE_DIRS}
)

if(NOT SERVER_MODE)
    set(midicontroller_SOURCES
        ${midicontroller_SOURCES}
        midicontrollergui.cpp
        midicontrollergui.ui
        midicontrollerdialog.ui
        midicontrollermappingdialog.ui
    )
    set(midicontroller_HEADERS
        ${midicontroller_HEADERS}
        midicontrollergui.h
    )

    set(TARGET_NAME ${PLUGINS_PREFIX}midicontroller)
    set(TARGET_LIB "Qt::Widgets")
    set(TARGET_LIB_GUI "sdrgui")
    set(INSTALL_FOLDER ${INSTALL_PLUGINS_DIR})
else()
    set(TARGET_NAME ${PLUGINSSRV_PREFIX}midicontrollersrv)
    set(TARGET_LIB "")
    set(TARGET_LIB_GUI "")
    set(INSTALL_FOLDER ${INSTALL_PLUGINSSRV_DIR})
endif()

if(NOT Qt6_FOUND)
    add_library(${TARGET_NAME} ${midicontroller_SOURCES})
else()
    qt_add_plugin(${TARGET_NAME} CLASS_NAME MIDIControllerPlugin)
    target_sources(${TARGET_NAME} PRIVATE ${midicontroller_SOURCES})
endif()

if(NOT BUILD_SHARED_LIBS)
    set_property(GLOBAL APPEND PROPERTY STATIC_PLUGINS_PROPERTY ${TARGET_NAME})
endif()

target_link_libraries(${TARGET_NAME} PRIVATE
    Qt::Core
    ${TARGET_LIB}
    sdrbase
    ${TARGET_LIB_GUI}
    ${RTMIDI_LIBRARIES}
)

install(TARGETS ${TARGET_NAME} DESTINATION ${INSTALL_FOLDER})

# Install debug symbols
if (WIN32)
    install(FILES $<TARGET_PDB_FILE:${TARGET_NAME}> CONFIGURATIONS Debug RelWithDebInfo DESTINATION ${INSTALL_FOLDER} )
endif()
