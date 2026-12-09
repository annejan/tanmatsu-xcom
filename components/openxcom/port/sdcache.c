// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See sdcache.h.

#include "sdcache.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdmmc_cmd.h"

#define SECTOR        512
#define LINE_SECTORS  32  // 16 KB, one card command
#define LINES         64  // 1 MB of PSRAM
#define SMALL_READ    8   // reads of fewer sectors go through the cache
#define NO_LINE       UINT32_MAX

static const char TAG[] = "sdcache";

typedef struct {
    uint32_t first;  // first sector of the line, NO_LINE if empty
    uint32_t used;   // for LRU: the access counter at the last use
} line_t;

static uint8_t*          data;  // LINES * LINE_SECTORS * SECTOR, aligned for DMA
static line_t            lines[LINES];
static SemaphoreHandle_t lock;
static volatile bool     ready;
static uint32_t          clock_now;
static uint32_t          hits, misses, bypass;

esp_err_t __real_sdmmc_read_sectors(sdmmc_card_t* card, void* dst, size_t start_sector, size_t sector_count);
esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t* card, const void* src, size_t start_sector, size_t sector_count);
esp_err_t __real_sdmmc_erase_sectors(sdmmc_card_t* card, size_t start_sector, size_t sector_count,
                                     sdmmc_erase_arg_t arg);

void sdcache_init(void)
{
    if (ready) {
        return;
    }
    lock = xSemaphoreCreateMutex();
    // The SD host DMAs straight into an aligned buffer; 128 is a safe
    // multiple of the cache line (port-game skill, storage-memory.md).
    data = heap_caps_aligned_alloc(128, (size_t)LINES * LINE_SECTORS * SECTOR, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (lock == NULL || data == NULL) {
        ESP_LOGW(TAG, "No memory: reads go straight to the card");
        return;
    }
    for (int i = 0; i < LINES; i++) {
        lines[i].first = NO_LINE;
    }
    ready = true;
    ESP_LOGI(TAG, "%d KB read cache, %d KB lines", LINES * LINE_SECTORS * SECTOR / 1024, LINE_SECTORS * SECTOR / 1024);
}

void sdcache_report(void)
{
    if (ready) {
        ESP_LOGI(TAG, "%lu hits, %lu misses, %lu large reads", (unsigned long)hits, (unsigned long)misses,
                 (unsigned long)bypass);
    }
}

// The line that holds `sector`, filled from the card if needed. Under lock.
static const uint8_t* line_for(sdmmc_card_t* card, uint32_t sector, esp_err_t* err)
{
    const uint32_t first = sector - sector % LINE_SECTORS;
    int            empty = -1, oldest = 0;
    for (int i = 0; i < LINES; i++) {
        if (lines[i].first == first) {
            lines[i].used = ++clock_now;
            hits++;
            return data + (size_t)i * LINE_SECTORS * SECTOR;
        }
        if (lines[i].first == NO_LINE) {
            empty = i;
        } else if (lines[i].used < lines[oldest].used) {
            oldest = i;
        }
    }
    const int i = empty >= 0 ? empty : oldest;
    // A line must not reach past the end of the card.
    uint32_t count = LINE_SECTORS;
    const uint32_t capacity = (uint32_t)card->csd.capacity;
    if (capacity != 0 && first + count > capacity) {
        count = capacity - first;
    }
    uint8_t* buf   = data + (size_t)i * LINE_SECTORS * SECTOR;
    lines[i].first = NO_LINE;
    *err           = __real_sdmmc_read_sectors(card, buf, first, count);
    if (*err != ESP_OK) {
        return NULL;
    }
    lines[i].first = first;
    lines[i].used  = ++clock_now;
    misses++;
    return buf;
}

static void drop(uint32_t start, uint32_t count)
{
    for (int i = 0; i < LINES; i++) {
        if (lines[i].first != NO_LINE && lines[i].first < start + count && start < lines[i].first + LINE_SECTORS) {
            lines[i].first = NO_LINE;
        }
    }
}

esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t* card, void* dst, size_t start_sector, size_t sector_count)
{
    if (!ready || sector_count >= SMALL_READ) {
        // Large reads already go to the card in few commands.
        if (ready) {
            bypass++;
        }
        return __real_sdmmc_read_sectors(card, dst, start_sector, sector_count);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    uint8_t*  out = dst;
    for (size_t s = start_sector; s < start_sector + sector_count; s++) {
        const uint8_t* line = line_for(card, s, &err);
        if (line == NULL) {
            break;
        }
        memcpy(out, line + (s % LINE_SECTORS) * SECTOR, SECTOR);
        out += SECTOR;
    }
    xSemaphoreGive(lock);
    if (err != ESP_OK) {
        // The line read failed: try the sectors asked for alone.
        return __real_sdmmc_read_sectors(card, dst, start_sector, sector_count);
    }
    return ESP_OK;
}

esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t* card, const void* src, size_t start_sector, size_t sector_count)
{
    if (!ready) {
        return __real_sdmmc_write_sectors(card, src, start_sector, sector_count);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    // Drop first, under the lock: no read can bring the old data back.
    drop(start_sector, sector_count);
    esp_err_t err = __real_sdmmc_write_sectors(card, src, start_sector, sector_count);
    xSemaphoreGive(lock);
    return err;
}

esp_err_t __wrap_sdmmc_erase_sectors(sdmmc_card_t* card, size_t start_sector, size_t sector_count,
                                     sdmmc_erase_arg_t arg)
{
    if (!ready) {
        return __real_sdmmc_erase_sectors(card, start_sector, sector_count, arg);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    drop(start_sector, sector_count);
    esp_err_t err = __real_sdmmc_erase_sectors(card, start_sector, sector_count, arg);
    xSemaphoreGive(lock);
    return err;
}
