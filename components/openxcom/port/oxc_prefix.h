// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Force-included in front of every OpenXcom and yaml-cpp source file
// (components/openxcom/CMakeLists.txt). Declarations that picolibc does not
// have and upstream expects from a POSIX libc.

#pragma once

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

FILE* popen(const char* command, const char* mode);
int pclose(FILE* stream);

#ifdef __cplusplus
}
#endif
