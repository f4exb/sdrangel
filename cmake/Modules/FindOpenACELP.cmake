if (NOT OPENACELP_FOUND)
    FIND_PATH(
        OPENACELP_INCLUDE_DIR
        NAMES openacelp.h
        HINTS ${OPENACELP_DIR}/include
              ${CMAKE_INSTALL_PREFIX}/include
        PATHS /usr/local/include
              /usr/include
    )

    FIND_LIBRARY(
        OPENACELP_LIBRARIES
        NAMES openacelp libopenacelp
        HINTS ${OPENACELP_DIR}/lib
              ${OPENACELP_DIR}/lib64
              ${CMAKE_INSTALL_PREFIX}/lib
              ${CMAKE_INSTALL_PREFIX}/lib64
        PATHS /usr/local/lib
              /usr/local/lib64
              /usr/lib
              /usr/lib64
    )

    if (OPENACELP_INCLUDE_DIR AND OPENACELP_LIBRARIES)
        set(OPENACELP_FOUND TRUE CACHE INTERNAL "OpenACELP found")
        message(STATUS "Found OpenACELP: ${OPENACELP_INCLUDE_DIR}, ${OPENACELP_LIBRARIES}")
    else()
        set(OPENACELP_FOUND FALSE CACHE INTERNAL "OpenACELP found")
        message(STATUS "OpenACELP not found")
    endif()

    INCLUDE(FindPackageHandleStandardArgs)
    FIND_PACKAGE_HANDLE_STANDARD_ARGS(OpenACELP DEFAULT_MSG OPENACELP_LIBRARIES OPENACELP_INCLUDE_DIR)
    MARK_AS_ADVANCED(OPENACELP_LIBRARIES OPENACELP_INCLUDE_DIR)
endif (NOT OPENACELP_FOUND)
