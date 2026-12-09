// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A sampling profiler, from tanmatsu-snes (first in tanmatsu-redalert). Every
// tick a task on core 0 preempts the game and records, for each registered
// task, where it was (saved program counter, return address, code addresses
// on its stack) and whether it was running, ready or waiting. OpenXcom loads
// its data on a second thread while the game task draws the loading screen,
// so up to PROFILER_TASKS tasks are sampled. The first 90 s (the start-up)
// and the last 60 s are kept; at leave they go to /sd/openxcom/profile.bin.
// Turn them into a report with tools/profile_report.py.
#pragma once

#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROFILER_TASKS 2

/// Start sampling. Call once, from any task.
void profiler_start(void);

/// Sample `task` from now on, as slot `slot` (0 the game, 1 the loader). It
/// must run on core 0, the sampler's core: only then is its saved context up
/// to date while the sampler runs.
void profiler_add(int slot, TaskHandle_t task);

/// Stop sampling `slot`. Call before the task is deleted.
void profiler_remove(int slot);

/// Stop sampling and write the samples to `path`.
void profiler_stop(const char* path);

#ifdef __cplusplus
}
#endif
