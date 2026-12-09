// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See profiler.h. The first word of a task's control block points at its
// saved context (an RvExcFrame); that is up to date whenever the task is not
// running, which it is not while this task, with a higher priority on the
// same core, runs. For the same reason profiler_remove() needs no lock: a
// task on core 0 cannot be half-way through it while the sampler runs.

#include "profiler.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/semphr.h"
#include "riscv/rvruntime-frames.h"
#include "soc/soc.h"

#define FIRST_SAMPLES 18000  // 90 s of two tasks at 100 Hz: the start-up
#define LAST_SAMPLES  12000  // then a ring with the last 60 s

#define STACK_CODE 20  // flash code addresses taken from the stack: a rough backtrace

typedef struct {
    uint32_t pc;
    uint32_t ra;
    uint32_t state;  // bits 0-7: eTaskState; bits 16-23: the slot
    uint32_t tick;
    uint32_t stack[STACK_CODE];
} sample_t;

static const char            TAG[] = "profiler";
static sample_t*             samples;
static volatile uint32_t     count;
static volatile bool         running;
static volatile TaskHandle_t targets[PROFILER_TASKS];
static SemaphoreHandle_t     done;

static sample_t* next_sample(void) {
    uint32_t n = count++;
    if (n < FIRST_SAMPLES) {
        return &samples[n];
    }
    return &samples[FIRST_SAMPLES + (n - FIRST_SAMPLES) % LAST_SAMPLES];
}

static void sample_task(void* arg) {
    (void)arg;
    while (running) {
        vTaskDelay(1);
        for (int slot = 0; slot < PROFILER_TASKS; slot++) {
            TaskHandle_t task = targets[slot];
            if (task == NULL) {
                continue;
            }
            sample_t*         s     = next_sample();
            const RvExcFrame* frame = *(const RvExcFrame* const*)task;
            memset(s, 0, sizeof(*s));
            s->pc    = frame->mepc;
            s->ra    = frame->ra;
            s->state = (uint32_t)eTaskGetState(task) | (uint32_t)slot << 16;
            s->tick  = xTaskGetTickCount();
            // Only code in flash: the game, FatFS and the C library. The
            // drivers and FreeRTOS in IRAM would fill the backtrace.
            const uint32_t* words = (const uint32_t*)(frame + 1);
            int             found = 0;
            for (int w = 0; w < 2048 && found < STACK_CODE; w++) {
                if (words[w] >= SOC_IROM_LOW && words[w] < SOC_IROM_HIGH) {
                    s->stack[found++] = words[w];
                }
            }
        }
    }
    xSemaphoreGive(done);
    vTaskDelete(NULL);
}

void profiler_start(void) {
    samples = heap_caps_calloc(FIRST_SAMPLES + LAST_SAMPLES, sizeof(sample_t), MALLOC_CAP_SPIRAM);
    done    = xSemaphoreCreateBinary();
    if (samples == NULL || done == NULL) {
        ESP_LOGW(TAG, "No memory for the samples");
        return;
    }
    running = true;
    xTaskCreatePinnedToCore(sample_task, "oxc-profiler", 3072, NULL, 10, NULL, 0);
}

void profiler_add(int slot, TaskHandle_t task) {
    if (slot >= 0 && slot < PROFILER_TASKS) {
        targets[slot] = task;
    }
}

void profiler_remove(int slot) {
    if (slot >= 0 && slot < PROFILER_TASKS) {
        targets[slot] = NULL;
    }
}

static int write_block(FILE* f, const sample_t* from, int n) {
    // In 1000-sample pieces: a short write shows where the card stopped
    for (int i = 0; i < n; i += 1000) {
        const int k = n - i < 1000 ? n - i : 1000;
        if (fwrite(from + i, sizeof(sample_t), k, f) != (size_t)k) {
            ESP_LOGE(TAG, "Write failed at sample %d", i);
            return -1;
        }
    }
    return 0;
}

void profiler_stop(const char* path) {
    if (!running) {
        return;
    }
    running = false;
    xSemaphoreTake(done, portMAX_DELAY);

    // In time order: the start-up, then the ring from its oldest sample
    const uint32_t total = count;
    const int      first = total < FIRST_SAMPLES ? (int)total : FIRST_SAMPLES;
    const uint32_t later = total - first;
    const int      kept  = later < LAST_SAMPLES ? (int)later : LAST_SAMPLES;
    const int      start = later < LAST_SAMPLES ? 0 : (int)(later % LAST_SAMPLES);

    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "Cannot open %s", path);
    } else {
        if (write_block(f, samples, first) == 0 &&
            write_block(f, samples + FIRST_SAMPLES + start, kept - start) == 0) {
            write_block(f, samples + FIRST_SAMPLES, start);
        }
        fclose(f);
        ESP_LOGI(TAG, "%d of %lu samples written to %s", first + kept, (unsigned long)total, path);
    }
    heap_caps_free(samples);
    samples = NULL;
}
