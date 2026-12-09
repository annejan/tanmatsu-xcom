// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// glibc's backtrace(), for OpenXcom's crash dump. port/oxc_stubs.cpp returns
// no frames; the badge's crash record has the stack.

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int backtrace(void** buffer, int size);

#ifdef __cplusplus
}
#endif
