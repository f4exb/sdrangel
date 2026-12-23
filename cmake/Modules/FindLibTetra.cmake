if (NOT LIBTETRA_FOUND)
    FIND_PATH(
        LIBTETRA_INCLUDE_DIR
        NAMES tetra/tetra.h
        HINTS ${LIBTETRA_DIR}/include
              ${CMAKE_INSTALL_PREFIX}/include
        PATHS /usr/local/include
              /usr/include
    )

    FIND_LIBRARY(
        LIBTETRA_LIBRARIES
        NAMES tetra libtetra
        HINTS ${LIBTETRA_DIR}/lib
              ${LIBTETRA_DIR}/lib64
              ${CMAKE_INSTALL_PREFIX}/lib
              ${CMAKE_INSTALL_PREFIX}/lib64
        PATHS /usr/local/lib
              /usr/local/lib64
              /usr/lib
              /usr/lib64
    )

    if (LIBTETRA_INCLUDE_DIR AND LIBTETRA_LIBRARIES)
        set(LIBTETRA_FOUND TRUE CACHE INTERNAL "libtetra found")
        message(STATUS "Found libtetra: ${LIBTETRA_INCLUDE_DIR}, ${LIBTETRA_LIBRARIES}")
    else()
        set(LIBTETRA_FOUND FALSE CACHE INTERNAL "libtetra found")
        message(STATUS "libtetra not found")
    endif()

    INCLUDE(FindPackageHandleStandardArgs)
    FIND_PACKAGE_HANDLE_STANDARD_ARGS(LibTetra DEFAULT_MSG LIBTETRA_LIBRARIES LIBTETRA_INCLUDE_DIR)
    MARK_AS_ADVANCED(LIBTETRA_LIBRARIES LIBTETRA_INCLUDE_DIR)
endif (NOT LIBTETRA_FOUND)
