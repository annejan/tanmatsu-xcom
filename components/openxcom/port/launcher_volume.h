// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// The volume that the player set in the launcher, 0 to 100, for the speaker or
/// for headphones, by what is plugged in. The first call reads the flash chip:
/// make it in app_main(), after nvs_flash_init() and bsp_device_initialize(), not
/// on a task whose stack is in PSRAM.
int launcher_volume(void);

#ifdef __cplusplus
}
#endif
