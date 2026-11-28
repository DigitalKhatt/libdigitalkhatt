/*
 * Copyright (c) 2026 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 */
#ifndef MP_FILE_ACCESS_H
#define MP_FILE_ACCESS_H

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

static inline int mp_file_readable(const char *path) {
#ifdef _WIN32
  return _access(path, 4) == 0; /* Windows CRT read permission mode. */
#else
  return access(path, R_OK) == 0;
#endif
}

#endif
