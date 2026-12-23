# SPDX-License-Identifier: GPL-3.0-or-later

# libtetra's CMakeLists.txt adds GCC warning/section flags unconditionally.
# Wrap them in a compiler check so MSVC builds too. Invoked from
# ExternalProject_Add as a PATCH_COMMAND. Idempotent.

if (NOT DEFINED LIBTETRA_SOURCE_DIR)
    message(FATAL_ERROR "patch_libtetra.cmake: LIBTETRA_SOURCE_DIR is not set")
endif()

set(cmakelists "${LIBTETRA_SOURCE_DIR}/CMakeLists.txt")
file(READ "${cmakelists}" content)

set(old_block "target_compile_options(tetra PRIVATE\n    -Wall -Wextra -ffunction-sections -fdata-sections\n)")
set(new_block "if(MSVC)\n    target_compile_options(tetra PRIVATE /W3)\nelse()\n    target_compile_options(tetra PRIVATE\n        -Wall -Wextra -ffunction-sections -fdata-sections\n    )\nendif()\n")

string(FIND "${content}" "${new_block}" already_patched)
if (NOT already_patched EQUAL -1)
    return()
endif()

string(FIND "${content}" "${old_block}" pos)
if (pos EQUAL -1)
    message(FATAL_ERROR "patch_libtetra.cmake: target_compile_options block not found in ${cmakelists}")
endif()

string(REPLACE "${old_block}" "${new_block}" content "${content}")
file(WRITE "${cmakelists}" "${content}")
