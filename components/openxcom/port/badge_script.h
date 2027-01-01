// SPDX-FileCopyrightText: 2026-2027 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The game played by a script, with nobody at the badge: keys.txt in the game's
// folder on the card (tools/keys.txt). Debug build only. One task in PSRAM,
// priority 7 on core 1, above the drawing: below it, it gets no time.
#pragma once

#ifndef OXC_RELEASE

#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char*   folder;                    // with keys.txt; the pictures go there
    QueueHandle_t events;                    // the BSP's input queue
    bool (*picture)(const char* path);       // writes the last picture; NULL: is there one?
    void (*move)(int dx, int dy);            // a USB mouse moved; NULL: the game has none
} badge_script_t;

// False when there is no keys.txt, and the player plays.
bool badge_script_start(const badge_script_t* with);

#ifdef __cplusplus
}
#endif

#endif
