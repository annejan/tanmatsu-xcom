// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// SDL 1.2 events for OpenXcom, made from the badge's keyboard. After
// tanmatsu-devilutionx's port/sdl12_events.c, which came from
// tanmatsu-duke3d's (relicensed from GPL-3.0-or-later to MIT by its author
// for these ports).
//
// The BSP reports PC set 1 scancodes; they become SDL 1.2 key events.
// X-COM is a mouse game, so the badge makes a pointer, as in Red Alert:
//
//   arrows             move the pointer (faster after one second held);
//                      against the edge of the screen, the battlescape
//                      scrolls (the game's own edge scroll)
//   left space         left mouse button
//   middle space       middle mouse button (hold it and move the pointer
//                      to drag-scroll the globe or the map); Space when a
//                      text field has the focus
//   right space        right mouse button
//   Fn + arrows        the arrow keys (rotate the globe, scroll the map)
//   Fn + Shift + Up    mouse wheel up; Fn + Shift + Down: wheel down
//   Fn + ] / Fn + [    Page Up / Page Down (level up and down)
//   Fn + H / Fn + E    Home / End
//   Fn + Backspace     Delete
//   Fn + Tab           Insert
//   Fn + C             Caps Lock
//   Fn + middle space  Space
//   Fn + F1 to F6      F7 to F12
//   Fn + F             show the frame rate
//   Fn + A             the picture's shape: square pixels (the globe round,
//                      the default), the whole panel, or as on DOS (4:3)
//
// The badge's own Shift, Ctrl and Alt keys are the real modifiers (Ctrl
// with a click is force fire, Alt with a click turns the unit). The volume
// keys change the speaker volume; the power button leaves the game.
//
// A USB mouse in the USB-A port (port/usb_mouse.c) moves the same pointer
// and clicks, as on a PC.

#include <SDL.h>

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "audio_out.h"
#include "crashlog.h"
#include "bsp/input.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "sdl12_tanmatsu.h"
#include "usb_mouse.h"


typedef struct {
    uint16_t pc;
    uint16_t sym;
} scancode_map_t;

// PC set 1 (BSP) to SDL 1.2 key symbol.
static const scancode_map_t scancode_map[] = {
    {BSP_INPUT_SCANCODE_ESC, SDLK_ESCAPE},
    {BSP_INPUT_SCANCODE_1, SDLK_1},
    {BSP_INPUT_SCANCODE_2, SDLK_2},
    {BSP_INPUT_SCANCODE_3, SDLK_3},
    {BSP_INPUT_SCANCODE_4, SDLK_4},
    {BSP_INPUT_SCANCODE_5, SDLK_5},
    {BSP_INPUT_SCANCODE_6, SDLK_6},
    {BSP_INPUT_SCANCODE_7, SDLK_7},
    {BSP_INPUT_SCANCODE_8, SDLK_8},
    {BSP_INPUT_SCANCODE_9, SDLK_9},
    {BSP_INPUT_SCANCODE_0, SDLK_0},
    {BSP_INPUT_SCANCODE_MINUS, SDLK_MINUS},
    {BSP_INPUT_SCANCODE_EQUAL, SDLK_EQUALS},
    {BSP_INPUT_SCANCODE_BACKSPACE, SDLK_BACKSPACE},
    {BSP_INPUT_SCANCODE_TAB, SDLK_TAB},
    {BSP_INPUT_SCANCODE_Q, SDLK_q},
    {BSP_INPUT_SCANCODE_W, SDLK_w},
    {BSP_INPUT_SCANCODE_E, SDLK_e},
    {BSP_INPUT_SCANCODE_R, SDLK_r},
    {BSP_INPUT_SCANCODE_T, SDLK_t},
    {BSP_INPUT_SCANCODE_Y, SDLK_y},
    {BSP_INPUT_SCANCODE_U, SDLK_u},
    {BSP_INPUT_SCANCODE_I, SDLK_i},
    {BSP_INPUT_SCANCODE_O, SDLK_o},
    {BSP_INPUT_SCANCODE_P, SDLK_p},
    {BSP_INPUT_SCANCODE_LEFTBRACE, SDLK_LEFTBRACKET},
    {BSP_INPUT_SCANCODE_RIGHTBRACE, SDLK_RIGHTBRACKET},
    {BSP_INPUT_SCANCODE_ENTER, SDLK_RETURN},
    {BSP_INPUT_SCANCODE_LEFTCTRL, SDLK_LCTRL},
    {BSP_INPUT_SCANCODE_A, SDLK_a},
    {BSP_INPUT_SCANCODE_S, SDLK_s},
    {BSP_INPUT_SCANCODE_D, SDLK_d},
    {BSP_INPUT_SCANCODE_F, SDLK_f},
    {BSP_INPUT_SCANCODE_G, SDLK_g},
    {BSP_INPUT_SCANCODE_H, SDLK_h},
    {BSP_INPUT_SCANCODE_J, SDLK_j},
    {BSP_INPUT_SCANCODE_K, SDLK_k},
    {BSP_INPUT_SCANCODE_L, SDLK_l},
    {BSP_INPUT_SCANCODE_SEMICOLON, SDLK_SEMICOLON},
    {BSP_INPUT_SCANCODE_APOSTROPHE, SDLK_QUOTE},
    {BSP_INPUT_SCANCODE_GRAVE, SDLK_BACKQUOTE},
    {BSP_INPUT_SCANCODE_LEFTSHIFT, SDLK_LSHIFT},
    {BSP_INPUT_SCANCODE_BACKSLASH, SDLK_BACKSLASH},
    {BSP_INPUT_SCANCODE_Z, SDLK_z},
    {BSP_INPUT_SCANCODE_X, SDLK_x},
    {BSP_INPUT_SCANCODE_C, SDLK_c},
    {BSP_INPUT_SCANCODE_V, SDLK_v},
    {BSP_INPUT_SCANCODE_B, SDLK_b},
    {BSP_INPUT_SCANCODE_N, SDLK_n},
    {BSP_INPUT_SCANCODE_M, SDLK_m},
    {BSP_INPUT_SCANCODE_COMMA, SDLK_COMMA},
    {BSP_INPUT_SCANCODE_DOT, SDLK_PERIOD},
    {BSP_INPUT_SCANCODE_SLASH, SDLK_SLASH},
    {BSP_INPUT_SCANCODE_RIGHTSHIFT, SDLK_RSHIFT},
    {BSP_INPUT_SCANCODE_KPASTERISK, SDLK_KP_MULTIPLY},
    {BSP_INPUT_SCANCODE_LEFTALT, SDLK_LALT},
    {BSP_INPUT_SCANCODE_CAPSLOCK, SDLK_CAPSLOCK},
    {BSP_INPUT_SCANCODE_F1, SDLK_F1},
    {BSP_INPUT_SCANCODE_F2, SDLK_F2},
    {BSP_INPUT_SCANCODE_F3, SDLK_F3},
    {BSP_INPUT_SCANCODE_F4, SDLK_F4},
    {BSP_INPUT_SCANCODE_F5, SDLK_F5},
    {BSP_INPUT_SCANCODE_F6, SDLK_F6},
    {BSP_INPUT_SCANCODE_F7, SDLK_F7},
    {BSP_INPUT_SCANCODE_F8, SDLK_F8},
    {BSP_INPUT_SCANCODE_F9, SDLK_F9},
    {BSP_INPUT_SCANCODE_F10, SDLK_F10},
    {BSP_INPUT_SCANCODE_NUMLOCK, SDLK_NUMLOCK},
    {BSP_INPUT_SCANCODE_SCROLLLOCK, SDLK_SCROLLOCK},
    {BSP_INPUT_SCANCODE_KP7, SDLK_KP7},
    {BSP_INPUT_SCANCODE_KP8, SDLK_KP8},
    {BSP_INPUT_SCANCODE_KP9, SDLK_KP9},
    {BSP_INPUT_SCANCODE_KPMINUS, SDLK_KP_MINUS},
    {BSP_INPUT_SCANCODE_KP4, SDLK_KP4},
    {BSP_INPUT_SCANCODE_KP5, SDLK_KP5},
    {BSP_INPUT_SCANCODE_KP6, SDLK_KP6},
    {BSP_INPUT_SCANCODE_KPPLUS, SDLK_KP_PLUS},
    {BSP_INPUT_SCANCODE_KP1, SDLK_KP1},
    {BSP_INPUT_SCANCODE_KP2, SDLK_KP2},
    {BSP_INPUT_SCANCODE_KP3, SDLK_KP3},
    {BSP_INPUT_SCANCODE_KP0, SDLK_KP0},
    {BSP_INPUT_SCANCODE_KPDOT, SDLK_KP_PERIOD},
    {BSP_INPUT_SCANCODE_F11, SDLK_F11},
    {BSP_INPUT_SCANCODE_F12, SDLK_F12},
    {BSP_INPUT_SCANCODE_ESCAPED_KPENTER, SDLK_KP_ENTER},
    {BSP_INPUT_SCANCODE_ESCAPED_RCTRL, SDLK_RCTRL},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_KPSLASH, SDLK_KP_DIVIDE},
    {BSP_INPUT_SCANCODE_ESCAPED_RALT, SDLK_RALT},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_HOME, SDLK_HOME},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_UP, SDLK_UP},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_PGUP, SDLK_PAGEUP},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT, SDLK_LEFT},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT, SDLK_RIGHT},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_END, SDLK_END},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN, SDLK_DOWN},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_PGDN, SDLK_PAGEDOWN},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_INSERT, SDLK_INSERT},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_DEL, SDLK_DELETE},
};

static SDLKey to_sym(uint32_t pc)
{
    for (size_t i = 0; i < sizeof(scancode_map) / sizeof(scancode_map[0]); i++) {
        if (scancode_map[i].pc == pc) {
            return (SDLKey)scancode_map[i].sym;
        }
    }
    return SDLK_UNKNOWN;
}

// Event queue

#define QUEUE_SIZE 128
static SDL_Event queue[QUEUE_SIZE];
static int queue_head, queue_count;

// An SDL_QUIT that did not fit: SDL_PumpEvents() puts it in when there is
// room. The power button's SDL_QUIT must not get lost in a full queue.
static bool quit_pending;

// False when the queue is full.
static bool push(const SDL_Event* ev)
{
    if (queue_count == QUEUE_SIZE) {
        if (ev->type == SDL_QUIT) {
            quit_pending = true;
            return true;  // it will come
        }
        return false;
    }
    queue[(queue_head + queue_count) % QUEUE_SIZE] = *ev;
    queue_count++;
    return true;
}

// SDL_EventState(): what the game wants of each event type. All start
// enabled. The game ignores motion while it puts the pointer back in the
// middle of the screen during a drag-scroll (BattlescapeState.cpp,
// Globe.cpp, MiniMapView.cpp).
static Uint8 event_enabled[SDL_NUMEVENTS] = {
    [0 ... SDL_NUMEVENTS - 1] = SDL_ENABLE,
};

// An event that the port makes. SDL_PushEvent() from the game always goes
// in, as in SDL 1.2.
static void post(const SDL_Event* ev)
{
    if (ev->type < SDL_NUMEVENTS && event_enabled[ev->type] == SDL_IGNORE) {
        return;
    }
    push(ev);
}

// Take every event of the types in `mask` out of the queue.
static void discard(Uint32 mask)
{
    int n = 0;
    for (int i = 0; i < queue_count; i++) {
        const SDL_Event* ev = &queue[(queue_head + i) % QUEUE_SIZE];
        if ((SDL_EVENTMASK(ev->type) & mask) == 0) {
            queue[(queue_head + n) % QUEUE_SIZE] = *ev;
            n++;
        }
    }
    queue_count = n;
}

Uint8 SDL_EventState(Uint8 type, int state)
{
    if (type == 0xFF) {  // SDL_ALLEVENTS
        Uint8 current = SDL_IGNORE;
        for (int t = 0; t < SDL_NUMEVENTS; t++) {
            if (event_enabled[t] != SDL_IGNORE) {
                current = SDL_ENABLE;
            }
            if (state == SDL_IGNORE || state == SDL_ENABLE) {
                event_enabled[t] = (Uint8)state;
            }
        }
        if (state == SDL_IGNORE || state == SDL_ENABLE) {
            discard(SDL_ALLEVENTS);
        }
        return current;
    }
    if (type >= SDL_NUMEVENTS) {
        return SDL_IGNORE;
    }
    const Uint8 current = event_enabled[type];
    if (state == SDL_IGNORE || state == SDL_ENABLE) {
        // As SDL 1.2: set the state, and discard the events of this type
        // that wait in the queue.
        event_enabled[type] = (Uint8)state;
        discard(SDL_EVENTMASK(type));
    }
    return current;
}

int SDL_PushEvent(SDL_Event* event)
{
    if (event == NULL) {
        return -1;
    }
    return push(event) ? 0 : -1;
}

// Keyboard state

static Uint8 key_state[SDLK_LAST];
static SDLMod mod_state;
static bool unicode_enabled;

static SDLMod mod_of(SDLKey sym)
{
    switch (sym) {
        case SDLK_LSHIFT: return KMOD_LSHIFT;
        case SDLK_RSHIFT: return KMOD_RSHIFT;
        case SDLK_LCTRL: return KMOD_LCTRL;
        case SDLK_RCTRL: return KMOD_RCTRL;
        case SDLK_LALT: return KMOD_LALT;
        case SDLK_RALT: return KMOD_RALT;
        default: return KMOD_NONE;
    }
}

// The character of a key on a US layout.
static Uint16 unicode_of(SDLKey sym)
{
    const bool shift = (mod_state & KMOD_SHIFT) != 0;
    if (sym >= SDLK_a && sym <= SDLK_z) {
        if (mod_state & KMOD_CTRL) {
            return (Uint16)(sym - SDLK_a + 1);  // Ctrl+A is 1, as on a PC
        }
        const bool upper = shift != ((mod_state & KMOD_CAPS) != 0);
        return upper ? (Uint16)(sym - SDLK_a + 'A') : (Uint16)sym;
    }
    if (sym == SDLK_RETURN || sym == SDLK_BACKSPACE || sym == SDLK_TAB || sym == SDLK_ESCAPE) {
        return (Uint16)sym;
    }
    if (sym >= 128) {
        return 0;
    }
    if (!shift) {
        return (Uint16)sym;
    }
    static const char unshifted[] = "1234567890-=[]\\;',./`";
    static const char shifted[] = "!@#$%^&*()_+{}|:\"<>?~";
    const char* p = strchr(unshifted, (int)sym);
    return (p != NULL && *p != '\0') ? (Uint16)shifted[p - unshifted] : (Uint16)sym;
}

// Key repeat, as SDL_EnableKeyRepeat() asks for. OpenXcom turns it on only
// while a text field has the focus (Interface/TextEdit.cpp).
static int repeat_delay_ms, repeat_interval_ms;
static SDLKey repeat_sym = SDLK_UNKNOWN;
static bool repeat_clean;  // the repeated key goes without modifiers
static int64_t repeat_next_us;

static bool fn_held;  // the badge's Fn key is down

// A key event. `clean`: the event carries no modifiers (Fn + arrows: the
// globe turns only on an arrow without Ctrl, Alt or Shift,
// InteractiveSurface.cpp).
//
// As in SDL 1.2 (SDL_PrivateKeyboard), a key-down carries the modifiers as
// they were before it, a key-up as they are after it: the left Shift's own
// key-down has no KMOD_LSHIFT, so the game's "previous unit" on left Shift
// (bound without modifiers) works.
static void push_key_ex(SDLKey sym, bool pressed, bool clean)
{
    if (sym == SDLK_UNKNOWN) {
        return;
    }
    const SDLMod mod = mod_of(sym);
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = pressed ? SDL_KEYDOWN : SDL_KEYUP;
    ev.key.state = pressed ? SDL_PRESSED : SDL_RELEASED;
    ev.key.keysym.sym = sym;
    if (pressed) {
        ev.key.keysym.mod = clean ? KMOD_NONE : mod_state;
        if (unicode_enabled && !clean) {
            ev.key.keysym.unicode = unicode_of(sym);
        }
    }
    if (mod != KMOD_NONE) {
        mod_state = (SDLMod)(pressed ? (mod_state | mod) : (mod_state & ~mod));
    }
    if (sym == SDLK_CAPSLOCK && pressed) {
        mod_state = (SDLMod)(mod_state ^ KMOD_CAPS);
    }
    if (!pressed) {
        ev.key.keysym.mod = clean ? KMOD_NONE : mod_state;
    }
    key_state[sym] = pressed ? SDL_PRESSED : SDL_RELEASED;
    post(&ev);

    if (pressed && mod == KMOD_NONE && sym != SDLK_CAPSLOCK && repeat_delay_ms > 0) {
        repeat_sym = sym;
        repeat_clean = clean;
        repeat_next_us = esp_timer_get_time() + (int64_t)repeat_delay_ms * 1000;
    } else if (!pressed && sym == repeat_sym) {
        repeat_sym = SDLK_UNKNOWN;
    }
}

static void repeat_keys(void)
{
    if (repeat_sym == SDLK_UNKNOWN || repeat_interval_ms <= 0) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    if (now < repeat_next_us) {
        return;
    }
    repeat_next_us = now + (int64_t)repeat_interval_ms * 1000;
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_KEYDOWN;
    ev.key.state = SDL_PRESSED;
    ev.key.keysym.sym = repeat_sym;
    ev.key.keysym.mod = repeat_clean ? KMOD_NONE : mod_state;
    if (unicode_enabled && !repeat_clean) {
        ev.key.keysym.unicode = unicode_of(repeat_sym);
    }
    post(&ev);
}

int SDL_EnableKeyRepeat(int delay, int interval)
{
    repeat_delay_ms = delay;
    repeat_interval_ms = interval;
    if (delay == 0) {
        repeat_sym = SDLK_UNKNOWN;
    }
    return 0;
}

void SDL_GetKeyRepeat(int* delay, int* interval)
{
    if (delay != NULL) *delay = repeat_delay_ms;
    if (interval != NULL) *interval = repeat_interval_ms;
}

int SDL_EnableUNICODE(int enable)
{
    const int previous = unicode_enabled;
    if (enable >= 0) {
        unicode_enabled = enable != 0;
    }
    return previous;
}

Uint8* SDL_GetKeyState(int* numkeys)
{
    if (numkeys != NULL) {
        *numkeys = SDLK_LAST;
    }
    return key_state;
}

SDLMod SDL_GetModState(void)
{
    return mod_state;
}

void SDL_SetModState(SDLMod modstate)
{
    mod_state = modstate;
}

// The names of SDL 1.2 (src/events/SDL_keyboard.c), for the controls menu.
char* SDL_GetKeyName(SDLKey key)
{
    static char ascii[128][2];
    switch (key) {
        case SDLK_BACKSPACE: return "backspace";
        case SDLK_TAB: return "tab";
        case SDLK_CLEAR: return "clear";
        case SDLK_RETURN: return "return";
        case SDLK_PAUSE: return "pause";
        case SDLK_ESCAPE: return "escape";
        case SDLK_SPACE: return "space";
        case SDLK_DELETE: return "delete";
        case SDLK_KP0: return "[0]";
        case SDLK_KP1: return "[1]";
        case SDLK_KP2: return "[2]";
        case SDLK_KP3: return "[3]";
        case SDLK_KP4: return "[4]";
        case SDLK_KP5: return "[5]";
        case SDLK_KP6: return "[6]";
        case SDLK_KP7: return "[7]";
        case SDLK_KP8: return "[8]";
        case SDLK_KP9: return "[9]";
        case SDLK_KP_PERIOD: return "[.]";
        case SDLK_KP_DIVIDE: return "[/]";
        case SDLK_KP_MULTIPLY: return "[*]";
        case SDLK_KP_MINUS: return "[-]";
        case SDLK_KP_PLUS: return "[+]";
        case SDLK_KP_ENTER: return "enter";
        case SDLK_KP_EQUALS: return "equals";
        case SDLK_UP: return "up";
        case SDLK_DOWN: return "down";
        case SDLK_RIGHT: return "right";
        case SDLK_LEFT: return "left";
        case SDLK_INSERT: return "insert";
        case SDLK_HOME: return "home";
        case SDLK_END: return "end";
        case SDLK_PAGEUP: return "page up";
        case SDLK_PAGEDOWN: return "page down";
        case SDLK_F1: return "f1";
        case SDLK_F2: return "f2";
        case SDLK_F3: return "f3";
        case SDLK_F4: return "f4";
        case SDLK_F5: return "f5";
        case SDLK_F6: return "f6";
        case SDLK_F7: return "f7";
        case SDLK_F8: return "f8";
        case SDLK_F9: return "f9";
        case SDLK_F10: return "f10";
        case SDLK_F11: return "f11";
        case SDLK_F12: return "f12";
        case SDLK_F13: return "f13";
        case SDLK_F14: return "f14";
        case SDLK_F15: return "f15";
        case SDLK_NUMLOCK: return "numlock";
        case SDLK_CAPSLOCK: return "caps lock";
        case SDLK_SCROLLOCK: return "scroll lock";
        case SDLK_RSHIFT: return "right shift";
        case SDLK_LSHIFT: return "left shift";
        case SDLK_RCTRL: return "right ctrl";
        case SDLK_LCTRL: return "left ctrl";
        case SDLK_RALT: return "right alt";
        case SDLK_LALT: return "left alt";
        case SDLK_RMETA: return "right meta";
        case SDLK_LMETA: return "left meta";
        case SDLK_LSUPER: return "left super";
        case SDLK_RSUPER: return "right super";
        case SDLK_MODE: return "alt gr";
        case SDLK_COMPOSE: return "compose";
        case SDLK_HELP: return "help";
        case SDLK_PRINT: return "print screen";
        case SDLK_SYSREQ: return "sys req";
        case SDLK_BREAK: return "break";
        case SDLK_MENU: return "menu";
        case SDLK_POWER: return "power";
        case SDLK_EURO: return "euro";
        case SDLK_UNDO: return "undo";
        default: break;
    }
    if (key > SDLK_SPACE && key < SDLK_DELETE) {
        ascii[key][0] = (char)key;  // "a", "1", "[" ...
        ascii[key][1] = '\0';
        return ascii[key];
    }
    return "unknown key";
}

// Mouse
//
// One pointer, in video-mode pixels, moved by the arrow keys and by a USB
// mouse. The buttons are down when the space key or the USB button is down.

static int   cursor_visible = SDL_ENABLE;
static Uint8 key_buttons;  // SDL_BUTTON() bits held by the space keys
static Uint8 usb_buttons;  // SDL_BUTTON() bits held by the USB mouse
static Uint8 mouse_buttons;  // what the game was told: key_buttons | usb_buttons
static int   mouse_dx, mouse_dy;  // moved since SDL_GetRelativeMouseState()
static int   mouse_x = 320, mouse_y = 240;  // the pointer, in screen pixels
static int   mode_w, mode_h;  // the video mode the pointer was put in

Uint8 SDL_GetMouseState(int* x, int* y)
{
    if (x != NULL) *x = mouse_x;
    if (y != NULL) *y = mouse_y;
    return mouse_buttons;
}

Uint8 SDL_GetRelativeMouseState(int* x, int* y)
{
    if (x != NULL) *x = mouse_dx;
    if (y != NULL) *y = mouse_dy;
    mouse_dx = mouse_dy = 0;
    return mouse_buttons;
}

static void clamp_mouse(void)
{
    int w, h;
    sdl12_video_size(&w, &h);
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_x >= w) mouse_x = w - 1;
    if (mouse_y >= h) mouse_y = h - 1;
}

#ifndef OXC_RELEASE
static atomic_int script_dx, script_dy;  // since the last SDL_PumpEvents()

void sdl12_events_script_move(int dx, int dy)
{
    atomic_fetch_add(&script_dx, dx);
    atomic_fetch_add(&script_dy, dy);
}
#endif

// A new video mode: the pointer starts in the middle of it.
static void follow_mode(void)
{
    int w, h;
    sdl12_video_size(&w, &h);
    if (w != mode_w || h != mode_h) {
        mode_w = w;
        mode_h = h;
        mouse_x = w / 2;
        mouse_y = h / 2;
    }
}

// Move the pointer and tell the game. `dx` and `dy` are the motion as the
// game gets it in xrel and yrel, also where the edge of the screen stops
// the pointer: a drag-scroll adds them up.
static void move_mouse(int dx, int dy)
{
    if (dx == 0 && dy == 0) {
        return;
    }
    mouse_dx += dx;
    mouse_dy += dy;
    mouse_x += dx;
    mouse_y += dy;
    clamp_mouse();
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_MOUSEMOTION;
    ev.motion.state = mouse_buttons;
    ev.motion.x = (Uint16)mouse_x;
    ev.motion.y = (Uint16)mouse_y;
    ev.motion.xrel = (Sint16)dx;
    ev.motion.yrel = (Sint16)dy;
    post(&ev);
}

// The game puts the pointer back in the middle during a drag-scroll, and
// back where it was after it. A motion event (with xrel 0) only when the
// game has not turned motion events off around the call.
void SDL_WarpMouse(Uint16 x, Uint16 y)
{
    follow_mode();  // a warp after a new mode stays where the game put it
    mouse_x = x;
    mouse_y = y;
    clamp_mouse();
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type         = SDL_MOUSEMOTION;
    ev.motion.state = mouse_buttons;
    ev.motion.x     = (Uint16)mouse_x;
    ev.motion.y     = (Uint16)mouse_y;
    post(&ev);
}

// There is no window to lose: the game always has the focus.
Uint8 SDL_GetAppState(void)
{
    return SDL_APPMOUSEFOCUS | SDL_APPINPUTFOCUS | SDL_APPACTIVE;
}

static void push_mouse_button(Uint8 button, bool pressed)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = pressed ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.button = button;
    ev.button.state = pressed ? SDL_PRESSED : SDL_RELEASED;
    ev.button.x = (Uint16)mouse_x;
    ev.button.y = (Uint16)mouse_y;
    post(&ev);
}

// One source (the space keys or the USB mouse) has a button down or up.
// The game hears of it when the button as a whole goes down or up.
static void set_button(Uint8* source, Uint8 button, bool pressed)
{
    const Uint8 bit = (Uint8)SDL_BUTTON(button);
    *source = (Uint8)(pressed ? (*source | bit) : (*source & ~bit));
    const Uint8 now = (Uint8)(key_buttons | usb_buttons);
    if ((now ^ mouse_buttons) & bit) {
        mouse_buttons = now;
        push_mouse_button(button, pressed);
    }
}

static void wheel(Uint8 button)
{
    push_mouse_button(button, true);
    push_mouse_button(button, false);
}

// The USB mouse. One count is half a pixel of a 320 pixel wide mode.
static void poll_mouse(void)
{
    static const Uint8 sdl_button[3] = {SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE};
    static uint8_t before;  // the buttons at the last report: bit 0 left, bit 1 right, bit 2 middle
    static int     rest_x, rest_y;  // counts that did not make a whole pixel yet
    static int64_t last_poll_us;
    // A click that began and ended between two frames. The game looks at
    // the buttons one time in a frame, and events that undo each other
    // before that are no click to it. So it gets the first half at once,
    // and the second half two frames later.
    static uint8_t  owed;
    static unsigned owed_frame;
    if (owed != 0 && sdl12_video_frame_number() - owed_frame >= 2) {
        for (int b = 0; b < 3; b++) {
            if (owed & (1 << b)) {
                set_button(&usb_buttons, sdl_button[b], (before >> b) & 1);
            }
        }
        owed = 0;
    }

    const int64_t now_us = esp_timer_get_time();
    // Movement over a long gap (a level that loads) is no aim of the player.
    const bool stale = now_us - last_poll_us > 250000;
    last_poll_us = now_us;

    int dx, dy, wheel_steps;
    uint8_t now, changed;
    if (!usb_mouse_poll(&dx, &dy, &wheel_steps, &now, &changed)) {
        return;
    }
    if (stale) {
        dx = dy = 0;
        rest_x = rest_y = 0;
    }
    if (dx != 0 || dy != 0) {
        const int den = 640;
        rest_x += dx * mode_w;
        rest_y += dy * mode_w;
        const int mx = rest_x / den;
        const int my = rest_y / den;
        rest_x -= mx * den;
        rest_y -= my * den;
        move_mouse(mx, my);
    }
    for (int b = 0; b < 3; b++) {
        const bool pressed = (now >> b) & 1;
        if ((now ^ before) & (1 << b)) {
            set_button(&usb_buttons, sdl_button[b], pressed);
        } else if ((changed & (1 << b)) && !(owed & (1 << b))) {
            set_button(&usb_buttons, sdl_button[b], !pressed);
            owed       |= (uint8_t)(1 << b);
            owed_frame  = sdl12_video_frame_number();
        }
    }
    before = now;
    // One step of the wheel is a press and a release of button 4 (up) or 5.
    for (; wheel_steps > 0; wheel_steps--) {
        wheel(SDL_BUTTON_WHEELUP);
    }
    for (; wheel_steps < 0; wheel_steps++) {
        wheel(SDL_BUTTON_WHEELDOWN);
    }
}

// The pointer on the arrow keys. It moves by speed times the real time
// since the last step, one step per frame the game shows (or every 100 ms
// when it shows none): a motion event for every pump would never let the
// game's event loop end while an arrow is held.
enum { DIR_UP = 1, DIR_DOWN = 2, DIR_LEFT = 4, DIR_RIGHT = 8 };
static uint8_t  arrow_dirs;  // the arrows that move the pointer now
static int64_t  arrow_since_us, arrow_last_us;
static unsigned arrow_last_frame;
static int64_t  arrow_rest_x, arrow_rest_y;  // millionths of a pixel

#define POINTER_SLOW   100   // game pixels per second at first
#define POINTER_FAST   400   // after POINTER_RAMP_US held
#define POINTER_HOLD_US  250000  // slow for this long, for precise aim
#define POINTER_RAMP_US 1000000

static void arrow_down(uint8_t dir)
{
    const bool first = arrow_dirs == 0;
    arrow_dirs |= dir;
    if (!first) {
        return;
    }
    arrow_since_us = arrow_last_us = esp_timer_get_time();
    arrow_last_frame = sdl12_video_frame_number();
    arrow_rest_x = arrow_rest_y = 0;
    // A tap moves the pointer one pixel.
    move_mouse((dir == DIR_RIGHT) - (dir == DIR_LEFT), (dir == DIR_DOWN) - (dir == DIR_UP));
}

static void arrow_up(uint8_t dir)
{
    arrow_dirs &= (uint8_t)~dir;
}

static void arrow_step(void)
{
    if (arrow_dirs == 0) {
        return;
    }
    const int64_t  now = esp_timer_get_time();
    const unsigned frame = sdl12_video_frame_number();
    if (frame == arrow_last_frame && now - arrow_last_us < 100000) {
        return;
    }
    int64_t dt = now - arrow_last_us;
    if (dt > 100000) {
        dt = 100000;
    }
    arrow_last_us = now;
    arrow_last_frame = frame;

    const int64_t held = now - arrow_since_us;
    int64_t speed = POINTER_SLOW;
    if (held >= POINTER_RAMP_US) {
        speed = POINTER_FAST;
    } else if (held > POINTER_HOLD_US) {
        speed = POINTER_SLOW + (POINTER_FAST - POINTER_SLOW) * (held - POINTER_HOLD_US) /
                                   (POINTER_RAMP_US - POINTER_HOLD_US);
    }
    speed = speed * mode_w / 320;  // game pixels: the game draws at 320x200

    const int sx = ((arrow_dirs & DIR_RIGHT) != 0) - ((arrow_dirs & DIR_LEFT) != 0);
    const int sy = ((arrow_dirs & DIR_DOWN) != 0) - ((arrow_dirs & DIR_UP) != 0);
    arrow_rest_x += sx * speed * dt;
    arrow_rest_y += sy * speed * dt;
    const int mx = (int)(arrow_rest_x / 1000000);
    const int my = (int)(arrow_rest_y / 1000000);
    arrow_rest_x -= (int64_t)mx * 1000000;
    arrow_rest_y -= (int64_t)my * 1000000;
    move_mouse(mx, my);
}

int SDL_ShowCursor(int toggle)
{
    if (toggle == SDL_ENABLE || toggle == SDL_DISABLE) {
        cursor_visible = toggle;
    }
    return cursor_visible;
}

// The game draws its own pointer (Interface/Cursor.cpp) and sets a blank
// system cursor. There is no system cursor: these only keep the objects.
static SDL_Cursor  default_cursor;
static SDL_Cursor* current_cursor = &default_cursor;

SDL_Cursor* SDL_CreateCursor(Uint8* data, Uint8* mask, int w, int h, int hot_x, int hot_y)
{
    (void)data;
    (void)mask;
    SDL_Cursor* cursor = calloc(1, sizeof(SDL_Cursor));
    if (cursor != NULL) {
        cursor->area.w = (Uint16)w;
        cursor->area.h = (Uint16)h;
        cursor->hot_x  = (Sint16)hot_x;
        cursor->hot_y  = (Sint16)hot_y;
    }
    return cursor;
}

void SDL_SetCursor(SDL_Cursor* cursor)
{
    if (cursor != NULL) {
        current_cursor = cursor;
    }
}

SDL_Cursor* SDL_GetCursor(void)
{
    return current_cursor;
}

void SDL_FreeCursor(SDL_Cursor* cursor)
{
    if (cursor == NULL || cursor == &default_cursor) {
        return;
    }
    if (cursor == current_cursor) {
        current_cursor = &default_cursor;
    }
    free(cursor);
}

// Badge input
//
// Every key that is down remembers what its press did, so that its release
// undoes that, whatever Fn or Shift did in the meantime.

enum {
    ACT_KEY,      // an SDL key; `clean`: without modifiers
    ACT_ARROW,    // moves the pointer; `value` is a DIR_ bit
    ACT_BUTTON,   // a mouse button; `value` is SDL_BUTTON_*
    ACT_WHEEL,    // the mouse wheel, again while held; `value` is SDL_BUTTON_WHEEL*
    ACT_SILENT,   // Shift with Fn: only picks the wheel, no key event
};

#define NAV_KEY(n) (0x10000u + (n))  // the space keys, which have no scancode
#define WHEEL_DELAY_US    400000
#define WHEEL_INTERVAL_US 100000

typedef struct {
    uint32_t pc;  // the physical key: a BSP scancode, or NAV_KEY()
    uint8_t  act;
    bool     clean;
    uint16_t value;
    int64_t  next_us;  // ACT_WHEEL: the next step
} held_key_t;

#define HELD_MAX 32
static held_key_t held[HELD_MAX];
static int        held_count;
static uint8_t    shift_keys;  // the Shift keys that are down: bit 0 left, bit 1 right

static void do_press(const held_key_t* k)
{
    switch (k->act) {
        case ACT_KEY: push_key_ex((SDLKey)k->value, true, k->clean); break;
        case ACT_ARROW: arrow_down((uint8_t)k->value); break;
        case ACT_BUTTON: set_button(&key_buttons, (Uint8)k->value, true); break;
        case ACT_WHEEL: wheel((Uint8)k->value); break;
        default: break;
    }
}

static void do_release(const held_key_t* k)
{
    switch (k->act) {
        case ACT_KEY: push_key_ex((SDLKey)k->value, false, k->clean); break;
        case ACT_ARROW: arrow_up((uint8_t)k->value); break;
        case ACT_BUTTON: set_button(&key_buttons, (Uint8)k->value, false); break;
        default: break;
    }
}

static void press(uint32_t pc, uint8_t act, uint16_t value, bool clean)
{
    for (int i = 0; i < held_count; i++) {
        if (held[i].pc == pc) {
            return;  // already down
        }
    }
    if (held_count == HELD_MAX) {
        return;  // a press that could not be released is worse than none
    }
    held_key_t* k = &held[held_count++];
    k->pc = pc;
    k->act = act;
    k->value = value;
    k->clean = clean;
    k->next_us = esp_timer_get_time() + WHEEL_DELAY_US;
    do_press(k);
}

static void release(uint32_t pc)
{
    for (int i = 0; i < held_count; i++) {
        if (held[i].pc == pc) {
            const held_key_t k = held[i];
            held[i] = held[--held_count];
            do_release(&k);
            return;
        }
    }
}

// Let go of everything: after events were lost, a key may stay down.
static void release_all(void)
{
    while (held_count > 0) {
        release(held[held_count - 1].pc);
    }
    for (int sym = 0; sym < SDLK_LAST; sym++) {
        if (key_state[sym]) {
            push_key_ex((SDLKey)sym, false, false);
        }
    }
    arrow_dirs = 0;
    fn_held = false;
    shift_keys = 0;
}

static void repeat_wheel(void)
{
    const int64_t now = esp_timer_get_time();
    for (int i = 0; i < held_count; i++) {
        if (held[i].act == ACT_WHEEL && now >= held[i].next_us) {
            held[i].next_us = now + WHEEL_INTERVAL_US;
            wheel((Uint8)held[i].value);
        }
    }
}

// Keys that are another key with Fn held.
static const struct {
    uint32_t pc;
    SDLKey   with_fn;
} fn_keys[] = {
    {BSP_INPUT_SCANCODE_F1, SDLK_F7},
    {BSP_INPUT_SCANCODE_F2, SDLK_F8},
    {BSP_INPUT_SCANCODE_F3, SDLK_F9},
    {BSP_INPUT_SCANCODE_F4, SDLK_F10},
    {BSP_INPUT_SCANCODE_F5, SDLK_F11},
    {BSP_INPUT_SCANCODE_F6, SDLK_F12},
    {BSP_INPUT_SCANCODE_RIGHTBRACE, SDLK_PAGEUP},
    {BSP_INPUT_SCANCODE_LEFTBRACE, SDLK_PAGEDOWN},
    {BSP_INPUT_SCANCODE_H, SDLK_HOME},
    {BSP_INPUT_SCANCODE_E, SDLK_END},
    {BSP_INPUT_SCANCODE_BACKSPACE, SDLK_DELETE},
    {BSP_INPUT_SCANCODE_TAB, SDLK_INSERT},
    {BSP_INPUT_SCANCODE_C, SDLK_CAPSLOCK},
};

static void handle_scancode(uint32_t code)
{
    const bool up = (code & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) != 0;
    code &= ~(uint32_t)BSP_INPUT_SCANCODE_RELEASE_MODIFIER;
    if (code == BSP_INPUT_SCANCODE_SPACE) {
        // The badge's three space keys, and the space bar of a USB keyboard
        // (components/badge_hid), also come as navigation events: those are
        // the ones that count.
        return;
    }
    if (code == BSP_INPUT_SCANCODE_FN) {
        fn_held = !up;
        return;
    }
    if (code == BSP_INPUT_SCANCODE_LEFTSHIFT || code == BSP_INPUT_SCANCODE_RIGHTSHIFT) {
        const uint8_t bit = code == BSP_INPUT_SCANCODE_LEFTSHIFT ? 1 : 2;
        shift_keys = (uint8_t)(up ? (shift_keys & ~bit) : (shift_keys | bit));
        if (!up && fn_held) {
            // Fn, then Shift, then Up or Down is the wheel: no left Shift
            // key-down for the game, which is "previous unit" in battle.
            press(code, ACT_SILENT, 0, false);
            return;
        }
    }
    if (up) {
        release(code);
        return;
    }

    uint8_t dir = 0;
    switch (code) {
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_UP: dir = DIR_UP; break;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN: dir = DIR_DOWN; break;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT: dir = DIR_LEFT; break;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT: dir = DIR_RIGHT; break;
        default: break;
    }
    if (dir != 0) {
        if (!fn_held) {
            press(code, ACT_ARROW, dir, false);
        } else if (shift_keys != 0 && (dir == DIR_UP || dir == DIR_DOWN)) {
            press(code, ACT_WHEEL, dir == DIR_UP ? SDL_BUTTON_WHEELUP : SDL_BUTTON_WHEELDOWN, false);
        } else {
            press(code, ACT_KEY, to_sym(code), true);
        }
        return;
    }

    if (fn_held) {
        if (code == BSP_INPUT_SCANCODE_F) {
            sdl12_video_toggle_fps();
            return;  // its release finds nothing to undo
        }
        if (code == BSP_INPUT_SCANCODE_A) {
            sdl12_video_cycle_aspect();
            return;
        }
        for (size_t i = 0; i < sizeof(fn_keys) / sizeof(fn_keys[0]); i++) {
            if (fn_keys[i].pc == code) {
                press(code, ACT_KEY, fn_keys[i].with_fn, false);
                return;
            }
        }
    }
    const SDLKey sym = to_sym(code);
    if (sym != SDLK_UNKNOWN) {
        press(code, ACT_KEY, sym, false);
    }
}

static void handle_navigation(const bsp_input_event_args_navigation_t* nav)
{
    uint8_t button;
    switch (nav->key) {
        case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
            button = SDL_BUTTON_LEFT;
            break;
        case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
            button = SDL_BUTTON_MIDDLE;
            break;
        case BSP_INPUT_NAVIGATION_KEY_SPACE_R:
            button = SDL_BUTTON_RIGHT;
            break;
        case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP:
        case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN:
            if (nav->state) {
                audio_set_volume(audio_get_volume() + (nav->key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP ? 5 : -5));
            }
            return;
        default:
            return;  // everything else also arrives as a scancode
    }
    const uint32_t pc = NAV_KEY(nav->key);
    if (!nav->state) {
        release(pc);
    } else if (button == SDL_BUTTON_MIDDLE && (fn_held || repeat_delay_ms > 0)) {
        // Fn + middle space, or middle space while a text field has the
        // focus (the only time OpenXcom turns key repeat on): Space.
        press(pc, ACT_KEY, SDLK_SPACE, false);
    } else {
        press(pc, ACT_BUTTON, button, false);
    }
}

// The BSP's input queue has 32 places, and what does not fit is lost. The
// game only looks for input once a frame, and not at all while it loads.
// One key is three or four events, and a USB mouse sends one for every
// report while a button is down. A lost key release is a key that stays
// down. So a task takes the events from the BSP at once, and keeps the ones
// the game wants in a queue with more room.
static QueueHandle_t bsp_queue, game_queue;
static TaskHandle_t  drain_handle;
static volatile bool drain_lost;  // the game's queue was full: an event is gone

// sdl12_events_stop() asks the task to end; the task says it has. The task
// ends by itself: deleted from outside, it could be in oxc_tanmatsu_quit()
// (a second press of the power button) and hold the log's or the card's
// lock, and the badge would hang instead of restarting.
static volatile bool drain_stop, drain_stopped;

// How long the task waits for an event before it looks at drain_stop again.
#define DRAIN_POLL_MS 50

static void drain_task(void* arg)
{
    (void)arg;
    bsp_input_event_t event;
    while (!drain_stop) {
        if (xQueueReceive(bsp_queue, &event, pdMS_TO_TICKS(DRAIN_POLL_MS)) != pdTRUE) {
            continue;
        }
        if (drain_stop) {
            // The event is for whoever reads the BSP's queue now (the error
            // message waits for a key).
            xQueueSendToFront(bsp_queue, &event, 0);
            break;
        }
        bool wanted = false;
        switch (event.type) {
            case INPUT_EVENT_TYPE_SCANCODE:
                wanted = true;
                break;
            case INPUT_EVENT_TYPE_ACTION:
                wanted = true;
                // The game leaves at the first press of the power button,
                // when it next looks for input. A second press is for a
                // game that does not: leave without it.
                if (event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event.args_action.state) {
                    static int presses;
                    if (++presses > 1) {
                        oxc_tanmatsu_quit();
                    }
                }
                break;
            case INPUT_EVENT_TYPE_NAVIGATION:
                switch (event.args_navigation.key) {
                    case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
                    case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
                    case BSP_INPUT_NAVIGATION_KEY_SPACE_R:
                    case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP:
                    case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN:
                        wanted = true;
                        break;
                    default:
                        break;  // everything else also arrives as a scancode
                }
                break;
            default:
                break;
        }
        if (wanted && xQueueSend(game_queue, &event, 0) != pdTRUE) {
            drain_lost = true;
        }
    }
    drain_stopped = true;
    vTaskDelete(NULL);
}

static void start_drain(void)
{
    if (bsp_input_get_queue(&bsp_queue) != ESP_OK || bsp_queue == NULL) {
        return;
    }
    game_queue = xQueueCreate(256, sizeof(bsp_input_event_t));
    if (game_queue == NULL) {
        game_queue = bsp_queue;  // no memory: read the BSP's queue, as before
        return;
    }
    // Above the USB host's tasks, below the picture and the sound. 8 KB, in
    // internal RAM: a second press of the power button runs
    // oxc_tanmatsu_quit() on this task (logging, I2C, FAT on the card).
    if (xTaskCreatePinnedToCore(drain_task, "oxc-input", 8192, NULL, 6, &drain_handle, 1) != pdPASS) {
        vQueueDelete(game_queue);
        game_queue = bsp_queue;
    }
}

void sdl12_events_stop(void)
{
    if (drain_handle == NULL) {
        return;
    }
    drain_stop = true;
    // A task in oxc_tanmatsu_quit() does not stop, and need not: it
    // restarts the badge. Do not wait for it for ever.
    for (int waited = 0; !drain_stopped && waited < 4 * DRAIN_POLL_MS; waited += 10) {
        vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
    }
    drain_handle = NULL;
}

void SDL_PumpEvents(void)
{
    // The game looks for events in every loop, also in a dialog that waits
    // for a key: it is not stuck while it does (port/crashlog.c).
    crashlog_progress();
    if (game_queue == NULL) {
        start_drain();
    }
    follow_mode();
    if (quit_pending && queue_count < QUEUE_SIZE) {
        SDL_Event quit;
        memset(&quit, 0, sizeof(quit));
        quit.type    = SDL_QUIT;
        quit_pending = false;
        push(&quit);
    }
    QueueHandle_t     input_queue = game_queue;
    bsp_input_event_t event;
    while (input_queue != NULL && queue_count < QUEUE_SIZE - 4 && xQueueReceive(input_queue, &event, 0) == pdTRUE) {
        switch (event.type) {
            case INPUT_EVENT_TYPE_SCANCODE:
                handle_scancode(event.args_scancode.scancode);
                break;
            case INPUT_EVENT_TYPE_NAVIGATION:
                handle_navigation(&event.args_navigation);
                break;
            case INPUT_EVENT_TYPE_ACTION:
                if (event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event.args_action.state) {
                    oxc_tanmatsu_leave();
                }
                break;
            default:
                break;
        }
    }
    if (drain_lost && (input_queue == NULL || uxQueueMessagesWaiting(input_queue) == 0)) {
        drain_lost = false;
        release_all();
    }
    if (queue_count < QUEUE_SIZE - 16) {
        poll_mouse();
#ifndef OXC_RELEASE
        move_mouse(atomic_exchange(&script_dx, 0), atomic_exchange(&script_dy, 0));
#endif
        arrow_step();
        repeat_wheel();
    }
    repeat_keys();
    sdl12_video_idle();
}

int SDL_PeepEvents(SDL_Event* events, int numevents, SDL_eventaction action, Uint32 mask)
{
    int found = 0;
    if (action == SDL_ADDEVENT) {
        int added = 0;
        while (added < numevents && push(&events[added])) {
            added++;
        }
        return added;
    }
    SDL_Event kept[QUEUE_SIZE];
    int n_kept = 0;
    for (int i = 0; i < queue_count; i++) {
        SDL_Event* ev = &queue[(queue_head + i) % QUEUE_SIZE];
        const bool match = (SDL_EVENTMASK(ev->type) & mask) != 0 && found < numevents;
        if (match) {
            if (events != NULL) {
                events[found] = *ev;
            }
            found++;
        }
        if (!match || action == SDL_PEEKEVENT) {
            kept[n_kept++] = *ev;
        }
    }
    if (action == SDL_GETEVENT) {
        memcpy(queue, kept, n_kept * sizeof(SDL_Event));
        queue_head = 0;
        queue_count = n_kept;
    }
    return found;
}

int SDL_PollEvent(SDL_Event* event)
{
    SDL_PumpEvents();
    return SDL_PeepEvents(event, 1, event ? SDL_GETEVENT : SDL_PEEKEVENT, SDL_ALLEVENTS);
}
