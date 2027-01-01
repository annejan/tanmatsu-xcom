// SPDX-FileCopyrightText: 2026-2027 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// See badge_script.h. Debug build only.

#include "badge_script.h"

#ifndef OXC_RELEASE

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bsp/input.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "soc/soc.h"

static const char TAG[] = "script";

static badge_script_t script;
static FILE*          steps;

// The card test. Where does malloc() put a sector buffer when the main internal
// RAM is full, and does the card take it? From tanmatsu-jazz2, j2_badge.c
// (348e661).
//
// FatFs allocates in the same way as this test unless
// CONFIG_FATFS_ALLOC_PREFER_EXTRAM is set. The SPM cannot do the card's
// transfers, but the SD driver sees that only for a buffer on a 64-byte
// boundary; any other one it copies. So the test leaves malloc() just two
// places, both in the SPM and on such a boundary: f_open() takes two blocks of
// 512, the long name's and the sector's. The file is there before and keeps its
// length: a write that fails loses no cluster of the card.

#define CARD_BYTES  100  // less than a sector: by way of FatFs's buffer
#define CARD_ROUNDS 3
#define MAIN_CAPS   (MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT)

static bool in_spm(uintptr_t at) { return at >= SOC_SPM_LOW && at < SOC_SPM_HIGH; }

static const char* region(uintptr_t at) {
    return at == 0 ? "none" : in_spm(at) ? "SPM" : esp_ptr_external_ram((void*)at) ? "PSRAM" : "main internal RAM";
}

static bool card_round(const char* name, int number) {
    uint8_t out[CARD_BYTES], in[CARD_BYTES] = {0};
    for (int i = 0; i < CARD_BYTES; i++) {
        out[i] = (uint8_t)(number * 31 + i);
    }
    int  fd      = open(name, O_RDWR);
    bool written = fd >= 0 && write(fd, out, sizeof(out)) == sizeof(out);
    written      = fd >= 0 && close(fd) == 0 && written;
    fd           = open(name, O_RDONLY);
    bool same    = fd >= 0 && read(fd, in, sizeof(in)) == sizeof(in) && memcmp(in, out, sizeof(in)) == 0;
    if (fd >= 0) {
        close(fd);
    }
    return written && same;
}

// Takes the free blocks of these regions, from `from` bytes down to `to`; each
// block holds the address of the one before. Returns the bytes.
static size_t card_fill(void*** held, size_t from, size_t to, uint32_t caps) {
    size_t taken = 0;
    for (size_t size = from; size >= to;) {
        void** const block = heap_caps_get_largest_free_block(caps) >= size ? heap_caps_malloc(size, caps) : NULL;
        // malloc()'s caps fit the SPM too, after the main RAM.
        if (block == NULL || (caps == MAIN_CAPS && in_spm((uintptr_t)block))) {
            heap_caps_free(block);
            size /= 2;
            continue;
        }
        *block = *held;
        *held  = block;
        taken += size;
    }
    return taken;
}

static void card_test(const char* name) {
    FILE* f     = fopen(name, "wb");
    bool  ready = f != NULL;
    for (int i = 0; ready && i < 1024; i++) {
        ready = fputc(0, f) != EOF;
    }
    ready = f != NULL && fclose(f) == 0 && ready;
    if (!ready || !card_round(name, 0)) {
        ESP_LOGE(TAG, "CARDTEST: FAIL, before the RAM was full");
        remove(name);
        return;
    }
    void* const place[2] = {heap_caps_aligned_alloc(64, 512, MALLOC_CAP_SPM), heap_caps_aligned_alloc(64, 512, MALLOC_CAP_SPM)};
    // All of the main internal RAM that malloc() can give, then the SPM to its
    // last 12 bytes. What is set aside for DMA stays free.
    void**       held     = NULL;
    const size_t main_ram = card_fill(&held, 32768, 512, MAIN_CAPS);
    const size_t dma_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    card_fill(&held, 12 << 8, 12, MALLOC_CAP_SPM);
    heap_caps_free(place[0]);
    heap_caps_free(place[1]);
    // volatile: the compiler may leave out a malloc() that only free() uses.
    void* volatile  long_name = malloc(512);
    void* volatile  sector    = malloc(512);
    const uintptr_t at        = (uintptr_t)sector;
    free(sector);
    free(long_name);
    int passed = 0;
    for (int i = 0; i < CARD_ROUNDS; i++) {
        passed += card_round(name, i + 1) ? 1 : 0;
    }
    while (held != NULL) {
        void** const before = *held;
        heap_caps_free(held);
        held = before;
    }
    remove(name);
#ifdef CONFIG_FATFS_ALLOC_PREFER_EXTRAM
    const char* const setting = "on";
#else
    const char* const setting = "off";
#endif
    ESP_LOGI(TAG, "CARDTEST: PREFER_EXTRAM %s; took %u bytes, for DMA %u free; malloc(512) then gives 0x%08x, %s", setting,
             (unsigned)main_ram, (unsigned)dma_free, (unsigned)at, region(at));
    ESP_LOGI(TAG, "CARDTEST: %s, %d of %d files written and read right",
             !in_spm(at) || at % 64 != 0 ? "SHOWS NOTHING" : passed == CARD_ROUNDS ? "PASS" : "FAIL", passed, CARD_ROUNDS);
}


// All keys go through the BSP's queue, as if the badge's keyboard sent them.
static void send(const bsp_input_event_t* event) {
    if (xQueueSend(script.events, event, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "An event was lost");
    }
}

static void send_key(uint32_t code, bool down) {
    bsp_input_event_t event      = {.type = INPUT_EVENT_TYPE_SCANCODE};
    event.args_scancode.scancode = code | (down ? 0 : BSP_INPUT_SCANCODE_RELEASE_MODIFIER);
    send(&event);
}

static void send_space(bsp_input_navigation_key_t key, bool down) {
    bsp_input_event_t event     = {.type = INPUT_EVENT_TYPE_NAVIGATION};
    event.args_navigation.key   = key;
    event.args_navigation.state = down;
    send(&event);
}

static void send_power_button(void) {
    bsp_input_event_t event = {.type = INPUT_EVENT_TYPE_ACTION};
    event.args_action.type  = BSP_INPUT_ACTION_TYPE_POWER_BUTTON;
    event.args_action.state = true;
    send(&event);
}

static void script_task(void* arg) {
    (void)arg;
    char path[96], line[80], what[16];
    while (!script.picture(NULL)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    const int64_t begin = esp_timer_get_time();
    while (fgets(line, sizeof(line), steps) != NULL) {
        float at;
        int   a = 0, b = 0;
        if (line[0] == '#' || sscanf(line, "%f %15s %d %d", &at, what, &a, &b) < 2) {
            continue;
        }
        const TickType_t hold = pdMS_TO_TICKS(a > 0 ? a : 100);
        const int64_t wait = begin + (int64_t)(at * 1000000) - esp_timer_get_time();
        if (wait > 0) {
            vTaskDelay(pdMS_TO_TICKS(wait / 1000));
        }
        ESP_LOGI(TAG, "AUTORUN %.1f s: %s", (double)at, what);
        if (strcmp(what, "cardtest") == 0) {
            snprintf(path, sizeof(path), "%s/cardtest.bin", script.folder);
            card_test(path);
        } else if (strcmp(what, "shot") == 0) {
            snprintf(path, sizeof(path), "%s/keys_%03d.raw", script.folder, (int)at);
            ESP_LOGI(TAG, "%s %s", path, script.picture(path) ? "written" : "FAILED");
        } else if (strcmp(what, "leave") == 0) {
            send_power_button();
        } else if (strcmp(what, "move") == 0) {
            if (script.move != NULL) {
                script.move(a, b);
            }
        } else if (strcmp(what, "left") == 0 || strcmp(what, "middle") == 0 || strcmp(what, "right") == 0) {
            const bsp_input_navigation_key_t key = what[0] == 'l'   ? BSP_INPUT_NAVIGATION_KEY_SPACE_L
                                                   : what[0] == 'm' ? BSP_INPUT_NAVIGATION_KEY_SPACE_M
                                                                    : BSP_INPUT_NAVIGATION_KEY_SPACE_R;
            send_space(key, true);
            vTaskDelay(hold);
            send_space(key, false);
        } else {
            const uint32_t code = strtoul(what, NULL, 16);
            send_key(code, true);
            vTaskDelay(hold);
            send_key(code, false);
        }
    }
    fclose(steps);
    ESP_LOGI(TAG, "AUTORUN done");
    vTaskSuspend(NULL);
}

bool badge_script_start(const badge_script_t* with) {
    char from[96], to[96];
    script = *with;
    snprintf(from, sizeof(from), "%s/keys.txt", script.folder);
    snprintf(to, sizeof(to), "%s/keys-done.txt", script.folder);
    if (access(from, F_OK) != 0) {
        return false;
    }
    // Without the other name a crash would start the same run again.
    remove(to);
    if (rename(from, to) != 0 || (steps = fopen(to, "r")) == NULL) {
        return false;
    }
    ESP_LOGI(TAG, "AUTORUN start: keys");
    return xTaskCreatePinnedToCoreWithCaps(script_task, "badge-script", 6144, NULL, 7, NULL, 1,
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
}

#endif
