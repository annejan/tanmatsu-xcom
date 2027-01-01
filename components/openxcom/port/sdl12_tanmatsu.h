// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// What the SDL 1.2 shim files (sdl12_*.c) share with each other and with the
// rest of the port.

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Size of the video mode the game set, or 640x480 before it set one.
void sdl12_video_size(int* w, int* h);

/// Called when the game looks for input. Puts a palette change on the panel
/// when the game did not draw a frame after it.
void sdl12_video_idle(void);

/// Show or hide the frame rate in the corner of the picture.
void sdl12_video_toggle_fps(void);

/// The next picture shape (Fn + A): as on DOS, square pixels, the whole
/// panel. The choice is kept on the SD card.
void sdl12_video_cycle_aspect(void);

/// How many frames the game has shown.
unsigned sdl12_video_frame_number(void);

#ifndef OXC_RELEASE
/// For badge_script.c: write the last picture, a line "width height" and then
/// the RGB565 pixels. With NULL it only tells whether the game showed one.
bool sdl12_video_dump(const char* path);

/// For badge_script.c: a mouse moved. From any task.
void sdl12_events_script_move(int dx, int dy);
#endif

/// Stop taking the badge's input events, so that somebody else can read
/// them (the error screen).
void sdl12_events_stop(void);

/// Start the sound task, if it does not run yet. False when it could not
/// start.
bool sdl12_audio_start(void);

/// Called when the power button is pressed: let the game save its settings
/// and stop (port/oxc_tanmatsu.cpp).
void oxc_tanmatsu_leave(void);

/// Return to the launcher at once. Does not return.
void oxc_tanmatsu_quit(void);

#ifdef __cplusplus
}
#endif
