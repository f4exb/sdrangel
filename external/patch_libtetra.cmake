# SPDX-License-Identifier: GPL-3.0-or-later

# libtetra build/source patches, applied from ExternalProject_Add as a
# PATCH_COMMAND. Idempotent.
#  - make the upstream GCC warning/section flags conditional for MSVC
#  - keep the 32-bit bit counters wrap-safe in the TMO and DMO receivers
#    (a long-running receiver wraps after ~33 h at 18 ksymbol/s and
#    slots_due() would otherwise walk millions of bogus slots)

if (NOT DEFINED LIBTETRA_SOURCE_DIR)
    message(FATAL_ERROR "patch_libtetra.cmake: LIBTETRA_SOURCE_DIR is not set")
endif()

set(cmakelists "${LIBTETRA_SOURCE_DIR}/CMakeLists.txt")
file(READ "${cmakelists}" content)

set(old_block "target_compile_options(tetra PRIVATE\n    -Wall -Wextra -ffunction-sections -fdata-sections\n)")
set(new_block "if(MSVC)\n    target_compile_options(tetra PRIVATE /W3)\nelse()\n    target_compile_options(tetra PRIVATE\n        -Wall -Wextra -ffunction-sections -fdata-sections\n    )\nendif()\n")

string(FIND "${content}" "${new_block}" already_patched)
if (already_patched EQUAL -1)
    string(FIND "${content}" "${old_block}" pos)
    if (pos EQUAL -1)
        message(FATAL_ERROR "patch_libtetra.cmake: target_compile_options block not found in ${cmakelists}")
    endif()
    string(REPLACE "${old_block}" "${new_block}" content "${content}")
    file(WRITE "${cmakelists}" "${content}")
endif()

foreach(src_name tmo_rx.c dmo_rx.c)
    set(src_file "${LIBTETRA_SOURCE_DIR}/src/${src_name}")
    file(READ "${src_file}" src)
    if (src MATCHES "bits_reached")
        continue()
    endif()
    string(REPLACE "\r\n" "\n" src "${src}")

    set(search_line "static const int8_t search_order[] = { 0, -2, 2, -4, 4 };")
    string(FIND "${src}" "${search_line}" search_pos)
    if (search_pos EQUAL -1)
        message(FATAL_ERROR "patch_libtetra.cmake: search_order not found in ${src_file}")
    endif()
    string(REPLACE "${search_line}"
        "${search_line}\n\n/* Wrap-safe \"wr has reached target\" for the 32-bit bit counters. */\nstatic inline bool bits_reached(uint32_t wr, uint32_t target)\n{\n    return (int32_t)(wr - target) >= 0;\n}"
        src "${src}")

    string(REPLACE "rx->core.wr >= rx->slot_start + SLOT_BITS + 2 * TIMING_SEARCH"
        "bits_reached(rx->core.wr, rx->slot_start + SLOT_BITS + 2 * TIMING_SEARCH)"
        src "${src}")
    string(REPLACE "rx->core.wr >= rx->cand_start + SLOT_BITS + TIMING_SEARCH"
        "bits_reached(rx->core.wr, rx->cand_start + SLOT_BITS + TIMING_SEARCH)"
        src "${src}")
    string(REPLACE "rx->core.wr >= rx->cand_start + SLOT_BITS + 2 * TIMING_SEARCH"
        "bits_reached(rx->core.wr, rx->cand_start + SLOT_BITS + 2 * TIMING_SEARCH)"
        src "${src}")
    string(REPLACE "rx->core.wr < rx->realign_start + SLOT_BITS + TIMING_SEARCH"
        "!bits_reached(rx->core.wr, rx->realign_start + SLOT_BITS + TIMING_SEARCH)"
        src "${src}")

    file(WRITE "${src_file}" "${src}")
endforeach()
