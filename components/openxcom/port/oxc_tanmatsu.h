// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// OpenXcom on the Tanmatsu: how the application starts the game and how the
// game gets back to the launcher. After tanmatsu-devilutionx's
// port/dvx_tanmatsu.h.

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Where the SD card is mounted, and the game's folder on it. It holds
// OpenXcom's own data (common/, standard/), the original game data (UFO/,
// TFTD/), and user/ with the settings (options.cfg), the saved games and the
// log. The player sees the folder as /openxcom on the card.
#define OXC_SD_MOUNT "/sd"
#define OXC_FOLDER   "/openxcom"
#define OXC_DATA_DIR OXC_SD_MOUNT OXC_FOLDER
#define OXC_USER_DIR OXC_DATA_DIR "/user"

// Is `name` (a path in the game's folder) in OXC_DATA_DIR? A folder counts.
bool oxc_tanmatsu_have(const char* name);

// Starts the game on a task of its own and returns at once. The display, the
// audio codec and the SD card must be up, and the card mounted at
// OXC_SD_MOUNT. `show_error` shows a text on the panel and waits until the
// player has read it. The game calls it when it has to stop.
void oxc_tanmatsu_start(void (*show_error)(const char* message));

// Goes back to the launcher at once. Does not return.
void oxc_tanmatsu_quit(void);

// The power button, from the game's task (port/sdl12_events.c). The first
// call asks the game to stop, as closing its window does on a desktop, so
// that it saves. A second call goes back to the launcher at once, and so
// does a game that has not stopped after five seconds.
void oxc_tanmatsu_leave(void);

#ifdef __cplusplus
}
#endif
