// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// SDL 1.2 threads on FreeRTOS tasks, and the few SDL 1.2 functions the
// other shim files do not have. OpenXcom starts one thread: StartState loads
// the rulesets and languages in it (yaml-cpp, deep and with exceptions)
// while the game task animates the loading screen.

#include <SDL.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "oxc_tanmatsu.h"
#include "profiler.h"

static char const TAG[] = "sdl-thread";

// The stack lives in PSRAM. yaml-cpp recurses through the rulesets and
// unwinds exceptions on it.
#define THREAD_STACK_SIZE (256 * 1024)

struct SDL_Thread {
    int (*fn)(void*);
    void*             data;
    int               status;
    TaskHandle_t      task;
    SemaphoreHandle_t done;
    bool              finished;  // fn has returned
};

static portMUX_TYPE thread_lock = portMUX_INITIALIZER_UNLOCKED;

static void free_thread(SDL_Thread* t)
{
    vSemaphoreDelete(t->done);
    free(t);
}

static void thread_entry(void* arg)
{
    SDL_Thread* t = (SDL_Thread*)arg;
#ifndef OXC_RELEASE
    profiler_add(1, xTaskGetCurrentTaskHandle());
#endif
    t->status = t->fn(t->data);
#ifndef OXC_RELEASE
    // Before the task goes: the sampler reads its control block.
    profiler_remove(1);
#endif
    taskENTER_CRITICAL(&thread_lock);
    t->finished = true;
    taskEXIT_CRITICAL(&thread_lock);
    // The waiter frees t: do not touch it after this.
    xSemaphoreGive(t->done);
    vTaskDeleteWithCaps(NULL);
}

SDL_Thread* SDL_CreateThread(int(SDLCALL* fn)(void*), void* data)
{
    SDL_Thread* t = (SDL_Thread*)calloc(1, sizeof(SDL_Thread));
    if (t == NULL) {
        SDL_SetError("Out of memory");
        return NULL;
    }
    t->fn   = fn;
    t->data = data;
    t->done = xSemaphoreCreateBinary();
    if (t->done == NULL ||
        xTaskCreatePinnedToCoreWithCaps(thread_entry, "oxc-thread", THREAD_STACK_SIZE, t, 5, &t->task, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        if (t->done != NULL) {
            vSemaphoreDelete(t->done);
        }
        free(t);
        SDL_SetError("Could not start a thread");
        return NULL;
    }
    ESP_LOGI(TAG, "Thread started, %d KB stack in PSRAM", THREAD_STACK_SIZE / 1024);
    return t;
}

// The same numbers as SDL_ThreadID(): the task handle. NULL is the thread
// that asks, as in SDL 1.2.
Uint32 SDL_GetThreadID(SDL_Thread* thread)
{
    return thread ? (Uint32)(uintptr_t)thread->task : SDL_ThreadID();
}

Uint32 SDL_ThreadID(void)
{
    return (Uint32)(uintptr_t)xTaskGetCurrentTaskHandle();
}

void SDL_WaitThread(SDL_Thread* thread, int* status)
{
    if (thread == NULL) {
        return;
    }
    xSemaphoreTake(thread->done, portMAX_DELAY);
    if (status != NULL) {
        *status = thread->status;
    }
    free_thread(thread);
}

// OpenXcom calls this when StartState goes, mostly after the loader has
// finished. A FreeRTOS task cannot be stopped safely in the middle of
// yaml-cpp (it may hold the heap lock or be between a throw and its catch).
// Nor can it be left to run: the other caller is ~Game, when the player
// leaves during loading, and ~Game deletes the Mod and the languages the
// loader still fills. So wait for it to finish. It runs on the same core at
// the same priority, and the wait blocks, so it gets the whole core. If it
// does not finish in time, go to the launcher rather than return into ~Game.
#define KILL_WAIT_MS 10000

void SDL_KillThread(SDL_Thread* thread)
{
    if (thread == NULL) {
        return;
    }
    taskENTER_CRITICAL(&thread_lock);
    const bool finished = thread->finished;
    taskEXIT_CRITICAL(&thread_lock);
    if (!finished) {
        ESP_LOGW(TAG, "SDL_KillThread: the thread still runs, waiting for it");
        if (xSemaphoreTake(thread->done, pdMS_TO_TICKS(KILL_WAIT_MS)) != pdTRUE) {
            ESP_LOGW(TAG, "SDL_KillThread: the thread did not finish in %d ms", KILL_WAIT_MS);
            oxc_tanmatsu_quit();  // does not return
        }
        xSemaphoreGive(thread->done);  // for SDL_WaitThread() below
    }
    SDL_WaitThread(thread, NULL);  // its semaphore is given or about to be
}

void SDL_Error(SDL_errorcode code)
{
    switch (code) {
        case SDL_ENOMEM:
            SDL_SetError("Out of memory");
            break;
        case SDL_EFREAD:
            SDL_SetError("Error reading from datastream");
            break;
        case SDL_EFWRITE:
            SDL_SetError("Error writing to datastream");
            break;
        case SDL_EFSEEK:
            SDL_SetError("Error seeking in datastream");
            break;
        default:
            SDL_SetError("Unknown SDL error");
            break;
    }
}

#ifndef SDL_snprintf
int SDL_snprintf(char* text, size_t maxlen, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(text, maxlen, fmt, ap);
    va_end(ap);
    return n;
}
#endif
