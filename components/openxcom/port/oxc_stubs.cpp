// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What OpenXcom links against that the badge does not have, or that the port
// leaves out.
//
// The hqx and xBRZ scalers are not built: hqx's init.cpp alone has a 64 MB
// table. Zoom.cpp still names them, so they link to these empty versions.
// The badge never calls them: the game runs with the display equal to its
// base resolution, and the PPA scales the picture (port/sdl12_video.c).

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cerrno>
#include <pwd.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "Engine/Scalers/hqx.h"
#include "Engine/Scalers/xbrz.h"

#include "execinfo.h"
#include "dlfcn.h"

void hqxInit(void) {}
void hq2x_32_rb(const uint32_t*, uint32_t, uint32_t*, uint32_t, int, int) {}
void hq3x_32_rb(const uint32_t*, uint32_t, uint32_t*, uint32_t, int, int) {}
void hq4x_32_rb(const uint32_t*, uint32_t, uint32_t*, uint32_t, int, int) {}

namespace xbrz
{
void scale(size_t, const uint32_t*, uint32_t*, int, int, ColorFormat, const ScalerCfg&, int, int) {}
}

extern "C" {

// CrossPlatform::getHome() asks $HOME first; port/oxc_tanmatsu.cpp sets it.
// This answer is only for a caller that asks the user database itself.
struct passwd* getpwuid(uid_t)
{
    static char dir[] = "/sd/openxcom/user";
    static char name[] = "player";
    static struct passwd pw;
    pw.pw_name = name;
    pw.pw_dir = dir;
    return &pw;
}

uid_t getuid(void)
{
    return 0;
}

mode_t umask(mode_t)
{
    return 0;
}

// Crash dumps: the badge's own crash record (port/crashlog.c) has the stack.
int backtrace(void**, int)
{
    return 0;
}

int dladdr(const void*, Dl_info*)
{
    return 0;
}

// Unicode.cpp asks iconv through a pipe on some systems; there is none.
FILE* popen(const char*, const char*)
{
    errno = ENOSYS;
    return nullptr;
}

int pclose(FILE*)
{
    return -1;
}

}
