/* SPDX-License-Identifier: GPL-3.0-or-later */

/*
 * libtetra uses GCC __attribute__ qualifiers (noinline, always_inline) that
 * MSVC does not understand. Force-include this header (-FI) in libtetra's C
 * sources when building with MSVC so the attributes expand to nothing.
 */
#ifndef SDRANGEL_LIBTETRA_MSVC_H
#define SDRANGEL_LIBTETRA_MSVC_H

#ifdef _MSC_VER
#define __attribute__(x)
#endif

#endif /* SDRANGEL_LIBTETRA_MSVC_H */
