// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// dladdr(), for OpenXcom's crash dump. port/oxc_stubs.cpp finds nothing.

#pragma once

typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} Dl_info;

#ifdef __cplusplus
extern "C" {
#endif

int dladdr(const void* addr, Dl_info* info);

#ifdef __cplusplus
}
#endif
