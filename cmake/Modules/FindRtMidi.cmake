#.rst:
# FindRtMidi
# ----------
#
# Try to find RtMidi, the realtime MIDI i/o C++ classes
# (https://github.com/thestk/rtmidi)
#
# Cache Variables: (probably not for direct use in your scripts)
#  RTMIDI_INCLUDE_DIR
#  RTMIDI_LIBRARY
#
# Non-cache variables you might use in your CMakeLists.txt:
#  RTMIDI_FOUND
#  RTMIDI_INCLUDE_DIRS
#  RTMIDI_LIBRARIES
#
# IMPORTED Targets
# ^^^^^^^^^^^^^^^^
#
# This module defines the :prop_tgt:`IMPORTED` target ``RtMidi::rtmidi``.
#
# SPDX-License-Identifier: BSL-1.0

# Ask pkg-config for hints
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
    set(_old_prefix_path "${CMAKE_PREFIX_PATH}")
    pkg_check_modules(PC_RTMIDI QUIET rtmidi)
    # Restore
    set(CMAKE_PREFIX_PATH "${_old_prefix_path}")
endif()

find_path(
    RTMIDI_INCLUDE_DIR
    NAMES rtmidi/RtMidi.h RtMidi.h
    PATH_SUFFIXES rtmidi include include/rtmidi
    HINTS ${PC_RTMIDI_INCLUDE_DIRS})

find_library(
    RTMIDI_LIBRARY
    NAMES rtmidi
    PATH_SUFFIXES lib
    HINTS ${PC_RTMIDI_LIBRARY_DIRS})

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(
    RtMidi
    REQUIRED_VARS RTMIDI_LIBRARY RTMIDI_INCLUDE_DIR)
mark_as_advanced(RTMIDI_INCLUDE_DIR RTMIDI_LIBRARY)

if(RTMIDI_FOUND)
    set(RTMIDI_INCLUDE_DIRS "${RTMIDI_INCLUDE_DIR}")
    set(RTMIDI_LIBRARIES "${RTMIDI_LIBRARY}")
    if(NOT TARGET RtMidi::rtmidi)
        add_library(RtMidi::rtmidi UNKNOWN IMPORTED)
        set_target_properties(
            RtMidi::rtmidi
            PROPERTIES IMPORTED_LINK_INTERFACE_LANGUAGES "CXX"
                       IMPORTED_LOCATION "${RTMIDI_LIBRARY}"
                       INTERFACE_INCLUDE_DIRECTORIES "${RTMIDI_INCLUDE_DIR}")
    endif()
endif()
