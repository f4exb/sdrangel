project(modemcellular)

set(modemcellular_SOURCES
    biquad.cpp
    calllistener.cpp
    callrouter.cpp
    carrierqueue.cpp
    carrierradio.cpp
    carrierwire.cpp
    cellularsystem.cpp
    clock.cpp
    compandor.cpp
    consoleleg.cpp
    dialplan.cpp
    echoendpoint.cpp
    echosuppressor.cpp
    emphasis.cpp
    firfilter.cpp
    musicendpoint.cpp
    sipaudio.cpp
    speechmeter.cpp
    testcaller.cpp
    timer.cpp
    tonegenerator.cpp
    txaudiosource.cpp
)

set(modemcellular_HEADERS
    audioendpoint.h
    biquad.h
    calllistener.h
    callrouter.h
    calltypes.h
    carrierbatch.h
    carrierqueue.h
    carrierradio.h
    carrierwire.h
    cellularsystem.h
    clock.h
    compandor.h
    consoleleg.h
    dialplan.h
    echoendpoint.h
    echosuppressor.h
    emphasis.h
    firfilter.h
    mobileleg.h
    musicendpoint.h
    sipaudio.h
    speechmeter.h
    testcaller.h
    timer.h
    tonegenerator.h
    txaudiosource.h
)

include_directories(
    ${CMAKE_SOURCE_DIR}/exports
    ${CMAKE_SOURCE_DIR}/sdrbase
)

add_library(modemcellular
    ${modemcellular_SOURCES}
)

# the radio primitives (filters, resampling, NCO, tone detection) are SDRangel's own
find_package(Threads REQUIRED)
target_link_libraries(modemcellular PUBLIC
    Qt::Core
    sdrbase
    Threads::Threads
)

# SIP calls (libre): without it the module builds without them
if (LIBRE_FOUND AND LIBRE_LIBRARIES AND ENABLE_FEATURE_CELLULAR_SIP)
    target_sources(modemcellular PRIVATE sipgateway.cpp sipgateway.h)
    target_include_directories(modemcellular PRIVATE ${LIBRE_INCLUDE_DIRS})
    # its headers stay inside (sipgateway.h has none of them): nothing that links the module links it
    target_link_libraries(modemcellular PRIVATE ${LIBRE_LIBRARIES})
    target_compile_definitions(modemcellular PUBLIC CELLULAR_SIP)
    if (LIBRE_DEPENDS)
        add_dependencies(modemcellular ${LIBRE_DEPENDS})
    endif()
    message(STATUS "Cellular: SIP calls with libre")
else()
    message(STATUS "Cellular: no SIP calls (ENABLE_FEATURE_CELLULAR_SIP=${ENABLE_FEATURE_CELLULAR_SIP}, libre >= 4.13.0 found: ${LIBRE_FOUND})")
endif()

install(TARGETS modemcellular DESTINATION ${INSTALL_LIB_DIR})
