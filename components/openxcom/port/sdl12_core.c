// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// After tanmatsu-duke3d's port/sdl12_core.c (relicensed from GPL-3.0-or-later
// to MIT by its author for this port).
//
// The parts of SDL 1.2 that OpenXcom uses and that are not video, input or
// sound: start-up, errors, time, RWops, mutexes, semaphores, and the
// joystick functions (there are no joysticks).

#include <SDL.h>

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crashlog.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

// Start-up

static Uint32 initialized;

int SDL_Init(Uint32 flags)
{
    return SDL_InitSubSystem(flags);
}

int SDL_InitSubSystem(Uint32 flags)
{
    initialized |= flags;
    return 0;
}

void SDL_QuitSubSystem(Uint32 flags)
{
    initialized &= ~flags;
}

Uint32 SDL_WasInit(Uint32 flags)
{
    return initialized & (flags ? flags : 0xFFFFFFFFu);
}

void SDL_Quit(void)
{
    initialized = 0;
}

const SDL_version* SDL_Linked_Version(void)
{
    static SDL_version version = {SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL};
    return &version;
}

// Errors

// One text per task: the loader thread and the game task run at the same
// time, and a Mix_GetError() or SDL_GetError() must not read the other
// one's error. A few tasks set errors (the game, the loader, the sound);
// past ERROR_TASKS, the slots are taken again in turn.
#define ERROR_TASKS 4

static struct {
    TaskHandle_t task;
    char         text[256];
} errors[ERROR_TASKS];
static int          error_next;
static portMUX_TYPE errors_lock = portMUX_INITIALIZER_UNLOCKED;

// The error text of the task that asks. NULL when it has none and `make` is
// false.
static char* error_text(bool make)
{
    const TaskHandle_t me   = xTaskGetCurrentTaskHandle();
    char*              text = NULL;
    taskENTER_CRITICAL(&errors_lock);
    for (int i = 0; i < ERROR_TASKS; i++) {
        if (errors[i].task == me) {
            text = errors[i].text;
            break;
        }
    }
    if (text == NULL && make) {
        const int i       = error_next;
        error_next        = (error_next + 1) % ERROR_TASKS;
        errors[i].task    = me;
        errors[i].text[0] = '\0';
        text              = errors[i].text;
    }
    taskEXIT_CRITICAL(&errors_lock);
    return text;
}

void SDL_SetError(const char* fmt, ...)
{
    char* text = error_text(true);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(errors[0].text), fmt, ap);
    va_end(ap);
}

char* SDL_GetError(void)
{
    static char none[1];
    char*       text = error_text(false);
    return text != NULL ? text : none;
}

void SDL_ClearError(void)
{
    char* text = error_text(false);
    if (text != NULL) {
        text[0] = '\0';
    }
}

// Time

Uint32 SDL_GetTicks(void)
{
    return (Uint32)(esp_timer_get_time() / 1000);
}

// Sleeps. OpenXcom calls SDL_Delay(1) after every turn of its main loop to
// leave the CPU alone until the next frame is due; the tick is 10 ms
// (CONFIG_FREERTOS_HZ=100), so vTaskDelay(1) would sleep up to 10 ms and
// make the frame rate uneven, and a busy wait would keep the game's core at
// 100 %. So whole ticks go to vTaskDelay(), and the rest is a sleep on a
// semaphore that a one-shot esp_timer gives: the core is free, and the wait
// is about as long as asked (some 20 us late).

#define SLEEPERS 8  // tasks that can sleep that way; others sleep in ticks

static struct sleeper {
    TaskHandle_t       task;
    esp_timer_handle_t timer;
    SemaphoreHandle_t  done;
} sleepers[SLEEPERS];
static portMUX_TYPE sleepers_lock = portMUX_INITIALIZER_UNLOCKED;

static void sleeper_wake(void* arg)
{
    xSemaphoreGive((SemaphoreHandle_t)arg);
}

// The timer and semaphore of the task that asks, made at its first sleep.
// A task that ends leaves its entry; a later task with the same handle uses
// it again.
static struct sleeper* sleeper_of_this_task(void)
{
    const TaskHandle_t me = xTaskGetCurrentTaskHandle();
    for (int i = 0; i < SLEEPERS; i++) {
        if (sleepers[i].task == me) {
            return &sleepers[i];
        }
    }
    SemaphoreHandle_t  done  = xSemaphoreCreateBinary();
    esp_timer_handle_t timer = NULL;
    if (done != NULL) {
        const esp_timer_create_args_t args = {.callback = sleeper_wake, .arg = done, .name = "sdl-delay"};
        if (esp_timer_create(&args, &timer) != ESP_OK) {
            timer = NULL;
        }
    }
    struct sleeper* s = NULL;
    if (timer != NULL) {
        taskENTER_CRITICAL(&sleepers_lock);
        for (int i = 0; i < SLEEPERS && s == NULL; i++) {
            if (sleepers[i].task == NULL) {
                s        = &sleepers[i];
                s->timer = timer;
                s->done  = done;
                s->task  = me;
            }
        }
        taskEXIT_CRITICAL(&sleepers_lock);
    }
    if (s == NULL) {
        if (timer != NULL) {
            esp_timer_delete(timer);
        }
        if (done != NULL) {
            vSemaphoreDelete(done);
        }
    }
    return s;
}

static void sleep_us(int64_t us)
{
    if (us <= 0) {
        return;
    }
    if (us < 50) {
        esp_rom_delay_us((uint32_t)us);  // shorter than two task switches
        return;
    }
    struct sleeper* s = sleeper_of_this_task();
    if (s == NULL || esp_timer_start_once(s->timer, (uint64_t)us) != ESP_OK) {
        vTaskDelay(1);  // no timer: sleep to the next tick
        return;
    }
    xSemaphoreTake(s->done, portMAX_DELAY);
}

void SDL_Delay(Uint32 ms)
{
    if (ms == 0) {
        taskYIELD();
        return;
    }
    const int64_t    end   = esp_timer_get_time() + (int64_t)ms * 1000;
    const TickType_t ticks = pdMS_TO_TICKS(ms);
    // vTaskDelay(n) sleeps between n - 1 and n ticks: one tick less than
    // asked never sleeps too long.
    if (ticks >= 2) {
        vTaskDelay(ticks - 1);
    }
    sleep_us(end - esp_timer_get_time());
}

// RWops

SDL_RWops* SDL_AllocRW(void)
{
    SDL_RWops* rw = (SDL_RWops*)calloc(1, sizeof(SDL_RWops));
    if (rw == NULL) {
        SDL_SetError("Out of memory");
    }
    return rw;
}

void SDL_FreeRW(SDL_RWops* area)
{
    free(area);
}

static int SDLCALL stdio_seek(SDL_RWops* rw, int offset, int whence)
{
    if (fseek(rw->hidden.stdio.fp, offset, whence) != 0) {
        SDL_SetError("fseek failed");
        return -1;
    }
    return (int)ftell(rw->hidden.stdio.fp);
}

static int SDLCALL stdio_read(SDL_RWops* rw, void* ptr, int size, int maxnum)
{
    // A long load or save draws no frames, but it is not stuck.
    crashlog_progress();
    size_t n = fread(ptr, size, maxnum, rw->hidden.stdio.fp);
    if (n == 0 && ferror(rw->hidden.stdio.fp)) {
        SDL_SetError("fread failed");
        return -1;
    }
    return (int)n;
}

static int SDLCALL stdio_write(SDL_RWops* rw, const void* ptr, int size, int num)
{
    crashlog_progress();
    size_t n = fwrite(ptr, size, num, rw->hidden.stdio.fp);
    if (n == 0 && ferror(rw->hidden.stdio.fp)) {
        SDL_SetError("fwrite failed");
        return -1;
    }
    return (int)n;
}

static int SDLCALL stdio_close(SDL_RWops* rw)
{
    if (rw->hidden.stdio.autoclose) {
        fclose(rw->hidden.stdio.fp);
    }
    SDL_FreeRW(rw);
    return 0;
}

SDL_RWops* SDL_RWFromFP(FILE* fp, int autoclose)
{
    SDL_RWops* rw = SDL_AllocRW();
    if (rw != NULL) {
        rw->seek = stdio_seek;
        rw->read = stdio_read;
        rw->write = stdio_write;
        rw->close = stdio_close;
        rw->hidden.stdio.fp = fp;
        rw->hidden.stdio.autoclose = autoclose;
    }
    return rw;
}

SDL_RWops* SDL_RWFromFile(const char* file, const char* mode)
{
    if (file == NULL || mode == NULL) {
        SDL_SetError("SDL_RWFromFile(): No file or no mode specified");
        return NULL;
    }
    FILE* fp = fopen(file, mode);
    if (fp == NULL) {
        SDL_SetError("Couldn't open %s", file);
        return NULL;
    }
    SDL_RWops* rw = SDL_RWFromFP(fp, 1);
    if (rw == NULL) {
        fclose(fp);
    }
    return rw;
}

static int SDLCALL mem_seek(SDL_RWops* rw, int offset, int whence)
{
    Uint8* base = rw->hidden.mem.base;
    Uint8* pos;
    switch (whence) {
        case RW_SEEK_SET:
            pos = base + offset;
            break;
        case RW_SEEK_CUR:
            pos = rw->hidden.mem.here + offset;
            break;
        case RW_SEEK_END:
            pos = rw->hidden.mem.stop + offset;
            break;
        default:
            SDL_SetError("Unknown value for 'whence'");
            return -1;
    }
    if (pos < base) {
        pos = base;
    }
    if (pos > rw->hidden.mem.stop) {
        pos = rw->hidden.mem.stop;
    }
    rw->hidden.mem.here = pos;
    return (int)(pos - base);
}

static int SDLCALL mem_read(SDL_RWops* rw, void* ptr, int size, int maxnum)
{
    if (size <= 0 || maxnum <= 0) {
        return 0;
    }
    size_t avail = (size_t)(rw->hidden.mem.stop - rw->hidden.mem.here);
    size_t num = avail / size;
    if (num > (size_t)maxnum) {
        num = maxnum;
    }
    memcpy(ptr, rw->hidden.mem.here, num * size);
    rw->hidden.mem.here += num * size;
    return (int)num;
}

static int SDLCALL mem_write(SDL_RWops* rw, const void* ptr, int size, int num)
{
    if (size <= 0 || num <= 0) {
        return 0;
    }
    size_t avail = (size_t)(rw->hidden.mem.stop - rw->hidden.mem.here);
    if ((size_t)num * size > avail) {
        num = (int)(avail / size);
    }
    memcpy(rw->hidden.mem.here, ptr, (size_t)num * size);
    rw->hidden.mem.here += (size_t)num * size;
    return num;
}

static int SDLCALL mem_write_const(SDL_RWops* rw, const void* ptr, int size, int num)
{
    (void)rw;
    (void)ptr;
    (void)size;
    (void)num;
    SDL_SetError("Can't write to read-only memory");
    return -1;
}

static int SDLCALL mem_close(SDL_RWops* rw)
{
    SDL_FreeRW(rw);
    return 0;
}

SDL_RWops* SDL_RWFromMem(void* mem, int size)
{
    SDL_RWops* rw = SDL_AllocRW();
    if (rw != NULL) {
        rw->seek = mem_seek;
        rw->read = mem_read;
        rw->write = mem_write;
        rw->close = mem_close;
        rw->hidden.mem.base = (Uint8*)mem;
        rw->hidden.mem.here = (Uint8*)mem;
        rw->hidden.mem.stop = (Uint8*)mem + size;
    }
    return rw;
}

SDL_RWops* SDL_RWFromConstMem(const void* mem, int size)
{
    SDL_RWops* rw = SDL_RWFromMem((void*)mem, size);
    if (rw != NULL) {
        rw->write = mem_write_const;
    }
    return rw;
}

// Joysticks: none yet.

int SDL_NumJoysticks(void)
{
    return 0;
}

const char* SDL_JoystickName(int device_index)
{
    (void)device_index;
    return NULL;
}

SDL_Joystick* SDL_JoystickOpen(int device_index)
{
    (void)device_index;
    SDL_SetError("No joysticks");
    return NULL;
}

void SDL_JoystickClose(SDL_Joystick* joystick)
{
    (void)joystick;
}

int SDL_JoystickNumAxes(SDL_Joystick* joystick)
{
    (void)joystick;
    return 0;
}

int SDL_JoystickNumButtons(SDL_Joystick* joystick)
{
    (void)joystick;
    return 0;
}

int SDL_JoystickNumHats(SDL_Joystick* joystick)
{
    (void)joystick;
    return 0;
}

int SDL_JoystickNumBalls(SDL_Joystick* joystick)
{
    (void)joystick;
    return 0;
}

int SDL_JoystickEventState(int state)
{
    (void)state;
    return SDL_IGNORE;
}

void SDL_JoystickUpdate(void)
{
}

Sint16 SDL_JoystickGetAxis(SDL_Joystick* joystick, int axis)
{
    (void)joystick;
    (void)axis;
    return 0;
}

Uint8 SDL_JoystickGetHat(SDL_Joystick* joystick, int hat)
{
    (void)joystick;
    (void)hat;
    return SDL_HAT_CENTERED;
}

Uint8 SDL_JoystickGetButton(SDL_Joystick* joystick, int button)
{
    (void)joystick;
    (void)button;
    return 0;
}

// Mutexes: recursive, as in SDL 1.2.

SDL_mutex* SDL_CreateMutex(void)
{
    return (SDL_mutex*)xSemaphoreCreateRecursiveMutex();
}

void SDL_DestroyMutex(SDL_mutex* mutex)
{
    if (mutex != NULL) {
        vSemaphoreDelete((SemaphoreHandle_t)mutex);
    }
}

int SDL_mutexP(SDL_mutex* mutex)
{
    if (mutex == NULL) {
        SDL_SetError("Passed a NULL mutex");
        return -1;
    }
    xSemaphoreTakeRecursive((SemaphoreHandle_t)mutex, portMAX_DELAY);
    return 0;
}

int SDL_mutexV(SDL_mutex* mutex)
{
    if (mutex == NULL) {
        SDL_SetError("Passed a NULL mutex");
        return -1;
    }
    xSemaphoreGiveRecursive((SemaphoreHandle_t)mutex);
    return 0;
}

// Semaphores: FreeRTOS counting semaphores. OpenXcom has one, between the
// game and the sound of the TFTD films (FlcPlayer.cpp).

#define SEM_MAX 0x7FFFFFFFu

SDL_sem* SDL_CreateSemaphore(Uint32 initial_value)
{
    SemaphoreHandle_t sem = xSemaphoreCreateCounting(SEM_MAX, initial_value < SEM_MAX ? initial_value : SEM_MAX);
    if (sem == NULL) {
        SDL_SetError("Out of memory");
    }
    return (SDL_sem*)sem;
}

void SDL_DestroySemaphore(SDL_sem* sem)
{
    if (sem != NULL) {
        vSemaphoreDelete((SemaphoreHandle_t)sem);
    }
}

int SDL_SemWaitTimeout(SDL_sem* sem, Uint32 ms)
{
    if (sem == NULL) {
        SDL_SetError("Passed a NULL semaphore");
        return -1;
    }
    TickType_t ticks = portMAX_DELAY;
    if (ms != SDL_MUTEX_MAXWAIT) {
        ticks = (TickType_t)((ms + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS);  // rounded up
    }
    return xSemaphoreTake((SemaphoreHandle_t)sem, ticks) == pdTRUE ? 0 : SDL_MUTEX_TIMEDOUT;
}

int SDL_SemWait(SDL_sem* sem)
{
    return SDL_SemWaitTimeout(sem, SDL_MUTEX_MAXWAIT);
}

int SDL_SemTryWait(SDL_sem* sem)
{
    return SDL_SemWaitTimeout(sem, 0);
}

int SDL_SemPost(SDL_sem* sem)
{
    if (sem == NULL) {
        SDL_SetError("Passed a NULL semaphore");
        return -1;
    }
    return xSemaphoreGive((SemaphoreHandle_t)sem) == pdTRUE ? 0 : -1;
}

Uint32 SDL_SemValue(SDL_sem* sem)
{
    return sem != NULL ? (Uint32)uxSemaphoreGetCount((SemaphoreHandle_t)sem) : 0;
}
